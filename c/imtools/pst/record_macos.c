#ifdef __APPLE__
#include "record.h"

#import <AVFoundation/AVFoundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int record_error(const char *message, NSError *error) {
  if (error)
    fprintf(stderr, "pst: %s: %s\n", message, error.localizedDescription.UTF8String);
  else
    fprintf(stderr, "pst: %s\n", message);
  return 1;
}

static void record_pump(void) {
  @autoreleasepool {
    if (![NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.025]])
      nanosleep(&(struct timespec){.tv_nsec = 25000000}, NULL);
  }
}

static bool record_wait(bool (^done)(void)) {
  uint64_t deadline = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + UINT64_C(15000000000);
  while (!done() && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < deadline)
    record_pump();
  return done();
}

@interface PstVideo : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
  AVAssetWriter *writer;
  AVAssetWriterInput *input;
  CMSampleBufferRef lastSample;
  CMTime firstFrame, firstWall, lastFrame;
  NSError *streamError;
  void (*started)(void);
  bool accepting, appendFailed;
}
@end

@implementation PstVideo
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
  (void)stream;
  dispatch_async(dispatch_get_main_queue(), ^{
    self->streamError = error;
  });
}

- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)frame ofType:(SCStreamOutputType)type {
  (void)stream;
  if (!accepting || appendFailed || type != SCStreamOutputTypeScreen || !CMSampleBufferGetImageBuffer(frame))
    return;
  NSArray<NSDictionary *> *attachments = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(frame, false);
  NSNumber *status = attachments.firstObject[SCStreamFrameInfoStatus];
  CMTime pts = CMSampleBufferGetPresentationTimeStamp(frame);
  if (!status || status.intValue != SCFrameStatusComplete || !CMTIME_IS_NUMERIC(pts) ||
      (lastSample && CMTimeCompare(pts, lastFrame) <= 0))
    return;
  if (!CMTIME_IS_NUMERIC(firstFrame)) {
    [writer startSessionAtSourceTime:pts];
    firstFrame = pts;
    firstWall = CMClockGetTime(CMClockGetHostTimeClock());
  }
  if (!input.readyForMoreMediaData)
    return;
  if (![input appendSampleBuffer:frame]) {
    appendFailed = true;
    return;
  }
  CMSampleBufferRef previous = lastSample;
  lastSample = (CMSampleBufferRef)CFRetain(frame);
  lastFrame = pts;
  if (previous)
    CFRelease(previous);
  else if (started)
    started();
}

- (void)dealloc {
  if (lastSample)
    CFRelease(lastSample);
}
@end

static bool record_stream(SCStream *stream, bool start, NSError **error) {
  __block bool done = false;
  __block NSError *result;
  void (^complete)(NSError *) = ^(NSError *e) {
    dispatch_async(dispatch_get_main_queue(), ^{
      result = e;
      done = true;
    });
  };
  if (start)
    [stream startCaptureWithCompletionHandler:complete];
  else
    [stream stopCaptureWithCompletionHandler:complete];
  bool answered = record_wait(^{
    return done;
  });
  *error = result;
  return answered && !result;
}

static int record_finish(PstVideo *video, CMTime stoppedAt, int fps) {
  CMTime frameDuration = CMTimeMake(1, fps);
  CMTime end = CMTimeAdd(video->firstFrame, CMTimeSubtract(stoppedAt, video->firstWall));
  CMTime finalFrame = CMTimeSubtract(end, frameDuration);
  if (CMTimeCompare(finalFrame, CMTimeAdd(video->lastFrame, frameDuration)) >= 0) {
    // A final duplicate frame keeps a static desktop visible through the recording's end.
    bool ready = record_wait(^bool {
      return video->input.readyForMoreMediaData || video->writer.status != AVAssetWriterStatusWriting;
    });
    CMSampleTimingInfo timing = {frameDuration, finalFrame, kCMTimeInvalid};
    CMSampleBufferRef copy = NULL;
    if (!ready || video->writer.status != AVAssetWriterStatusWriting ||
        CMSampleBufferCreateCopyWithNewTiming(kCFAllocatorDefault, video->lastSample, 1, &timing, &copy))
      return record_error("could not finish the final video frame", video->writer.error);
    bool appended = [video->input appendSampleBuffer:copy];
    CFRelease(copy);
    if (!appended)
      return record_error("could not finish the final video frame", video->writer.error);
  } else {
    end = CMTimeAdd(video->lastFrame, frameDuration);
  }
  [video->writer endSessionAtSourceTime:end];
  [video->input markAsFinished];
  __block bool done = false;
  [video->writer finishWritingWithCompletionHandler:^{
    dispatch_async(dispatch_get_main_queue(), ^{
      done = true;
    });
  }];
  if (!record_wait(^{
        return done;
      }) ||
      video->writer.status != AVAssetWriterStatusCompleted)
    return record_error("could not finalize the recording", video->writer.error);
  return 0;
}

static SCDisplay *record_display(SCShareableContent *content, const RecordOptions *opts) {
  CGDirectDisplayID wanted = CGMainDisplayID();
  if (opts->display >= 0) {
    CGDirectDisplayID ids[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, ids, &count) != kCGErrorSuccess || (unsigned)opts->display >= count)
      return nil;
    wanted = ids[opts->display];
  }
  Box region = opts->region;
  for (SCDisplay *display in content.displays) {
    if (opts->display >= 0 && display.displayID != wanted)
      continue;
    if (empty(region) ? display.displayID == wanted
                      : CGRectContainsRect(display.frame, CGRectMake(region.x, region.y, region.w, region.h)))
      return display;
  }
  return nil;
}

static int record_screen(const RecordOptions *opts) {
  __block SCShareableContent *content;
  __block NSError *contentError;
  __block bool enumerated = false;
  [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *available, NSError *e) {
    dispatch_async(dispatch_get_main_queue(), ^{
      content = available;
      contentError = e;
      enumerated = true;
    });
  }];
  __block bool cancelled = false;
  record_wait(^bool {
    cancelled = cancelled || opts->stopped();
    return enumerated || cancelled;
  });
  if (cancelled)
    return record_error("recording stopped before capturing video", nil);
  if (!content)
    return record_error("could not enumerate displays for recording", contentError);

  SCDisplay *display = record_display(content, opts);
  if (!display)
    return record_error(empty(opts->region) || opts->display >= 0
                            ? "the recording display is unavailable"
                            : "the recording region must be inside a single display",
                        nil);
  SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
  CGRect source = display.frame;
  source.origin = CGPointZero;
  if (!empty(opts->region))
    source = CGRectMake(opts->region.x - display.frame.origin.x, opts->region.y - display.frame.origin.y,
                        opts->region.w, opts->region.h);
  double scale = [SCShareableContent infoForFilter:filter].pointPixelScale;
  double w = 2 * ceil(source.size.width * scale / 2), h = 2 * ceil(source.size.height * scale / 2);
  if (!(w >= 2 && h >= 2 && w * h <= (512u << 20) / 4))
    return record_error("invalid or oversized recording region", nil);
  SCStreamConfiguration *cfg = [SCStreamConfiguration new];
  cfg.sourceRect = source;
  cfg.width = (size_t)w;
  cfg.height = (size_t)h;
  cfg.preservesAspectRatio = NO;
  cfg.pixelFormat = kCVPixelFormatType_32BGRA;
  cfg.minimumFrameInterval = CMTimeMake(1, opts->fps);
  cfg.queueDepth = 5;
  cfg.showsCursor = opts->cursor;
  cfg.colorSpaceName = kCGColorSpaceSRGB;

  NSURL *url = [[NSURL alloc] initFileURLWithFileSystemRepresentation:opts->path isDirectory:NO relativeToURL:nil];
  // AVAssetWriter creates the file itself, inside the private staging directory.
  if (unlink(opts->path) && errno != ENOENT) {
    fprintf(stderr, "pst: cannot prepare recording output: %s\n", strerror(errno));
    return 1;
  }
  NSError *error = nil;
  PstVideo *video = [PstVideo new];
  video->started = opts->started;
  video->writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
  if (!video->writer)
    return record_error("could not create MP4 writer", error);
  NSDictionary *settings = @{
    AVVideoCodecKey : AVVideoCodecTypeH264,
    AVVideoWidthKey : @(cfg.width),
    AVVideoHeightKey : @(cfg.height),
    AVVideoCompressionPropertiesKey : @{
      AVVideoExpectedSourceFrameRateKey : @(opts->fps),
      AVVideoAllowFrameReorderingKey : @NO,
    },
  };
  if (![video->writer canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo])
    return record_error("H.264 encoder cannot handle the recording region", nil);
  video->input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
  video->input.expectsMediaDataInRealTime = YES;
  if (![video->writer canAddInput:video->input])
    return record_error("could not configure the MP4 writer", nil);
  [video->writer addInput:video->input];

  SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:video];
  if (![stream addStreamOutput:video
                          type:SCStreamOutputTypeScreen
            sampleHandlerQueue:dispatch_get_main_queue()
                         error:&error])
    return record_error("could not configure the screen stream", error);
  if (![video->writer startWriting])
    return record_error("could not start the MP4 writer", video->writer.error);
  video->accepting = true;
  int status;
  if (record_stream(stream, true, &error)) {
    uint64_t deadline = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + UINT64_C(15000000000);
    while (!opts->stopped() && !video->streamError && !video->appendFailed &&
           video->writer.status == AVAssetWriterStatusWriting &&
           (video->lastSample || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < deadline))
      record_pump();
    CMTime stoppedAt = CMClockGetTime(CMClockGetHostTimeClock());
    video->accepting = false;
    bool streamStopped = video->streamError || record_stream(stream, false, &error);
    bool userStopped = video->streamError.code == SCStreamErrorUserStopped &&
                       [video->streamError.domain isEqualToString:SCStreamErrorDomain];
    if (video->streamError && !userStopped)
      status = record_error("screen recording ended unexpectedly", video->streamError);
    else if (video->appendFailed || video->writer.status != AVAssetWriterStatusWriting)
      status = record_error("could not encode a screen recording frame", video->writer.error);
    else if (!streamStopped && !userStopped)
      status = record_error("could not stop the screen stream", error);
    else if (!video->lastSample)
      status = record_error("no video frames were captured", nil);
    else
      status = record_finish(video, stoppedAt, opts->fps);
  } else {
    video->accepting = false;
    status = record_error("could not start the screen stream", error);
  }
  if (status && video->writer.status == AVAssetWriterStatusWriting)
    [video->writer cancelWriting];
  return status;
}

int pst_record_backend(const RecordOptions *opts) {
  @autoreleasepool {
    if (@available(macOS 14, *))
      return record_screen(opts);
    return record_error("screen recording requires macOS 14 or later", nil);
  }
}
#endif
