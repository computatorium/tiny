#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "record.h"
#include "../common/windows_argv.h"

#include <stdio.h>
#include <string.h>

static void close_handle(HANDLE *handle) {
  if (*handle)
    CloseHandle(*handle);
  *handle = NULL;
}

static bool recording_pipe(HANDLE pipe[2], int parentEnd) {
  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  return CreatePipe(&pipe[0], &pipe[1], &sa, 0) && SetHandleInformation(pipe[parentEnd], HANDLE_FLAG_INHERIT, 0);
}

typedef struct {
  char line[64];
  size_t length;
  bool started;
} Progress;

static void read_progress(const RecordOptions *opts, Progress *progress, const char *buf, DWORD n) {
  if (progress->started)
    return;
  for (DWORD i = 0; i < n; i++) {
    if (buf[i] == '\n') {
      progress->line[progress->length] = 0;
      if (!strncmp(progress->line, "frame=", 6) && strtoul(progress->line + 6, NULL, 10) > 0) {
        progress->started = true;
        if (opts->started)
          opts->started();
        return;
      }
      progress->length = 0;
    } else if (progress->length + 1 < sizeof progress->line) {
      progress->line[progress->length++] = buf[i];
    }
  }
}

static void drain_ffmpeg(const RecordOptions *opts, HANDLE pipe, Progress *progress) {
  char buf[4096];
  DWORD available, n;
  for (int i = 0; i < 8 && PeekNamedPipe(pipe, NULL, 0, NULL, &available, NULL) && available; i++) {
    if (!ReadFile(pipe, buf, available < sizeof buf ? available : sizeof buf, &n, NULL) || !n)
      break;
    if (progress)
      read_progress(opts, progress, buf, n);
    else
      fwrite(buf, 1, n, stderr);
  }
}

static int wait_ffmpeg(const RecordOptions *opts, HANDLE proc, HANDLE input, HANDLE output, HANDLE error) {
  ULONGLONG startupDeadline = GetTickCount64() + 15000, stopDeadline = 0;
  Progress progress = {0};
  for (;;) {
    drain_ffmpeg(opts, output, &progress);
    drain_ffmpeg(opts, error, NULL);
    DWORD wait = WaitForSingleObject(proc, 25);
    if (wait == WAIT_OBJECT_0) {
      drain_ffmpeg(opts, output, &progress);
      drain_ffmpeg(opts, error, NULL);
      DWORD code = (DWORD)-1;
      if (GetExitCodeProcess(proc, &code) && code == 0 && progress.started)
        return 0;
      fprintf(stderr, "pst: FFmpeg could not record video (exit code %lu)\n", (unsigned long)code);
      return 1;
    }
    if (wait != WAIT_TIMEOUT) {
      fputs("pst: cannot wait for FFmpeg\n", stderr);
      return 1;
    }
    ULONGLONG now = GetTickCount64();
    if (!stopDeadline && opts->stopped()) {
      DWORD n;
      WriteFile(input, "q\n", 2, &n, NULL);
      stopDeadline = now + 10000;
    }
    if (stopDeadline ? now >= stopDeadline : !progress.started && now >= startupDeadline) {
      fprintf(stderr, "pst: FFmpeg timed out while %s recording\n", stopDeadline ? "finalizing the" : "starting the");
      return 1;
    }
  }
}

int pst_record_backend(const RecordOptions *opts) {
  char exe[4096], command[16384], path[4140];
  const char *search = getenv("PATH");
  DWORD length = search && *search ? SearchPathA(search, "ffmpeg.exe", NULL, sizeof exe, exe, NULL) : 0;
  if (!length || length >= sizeof exe) {
    fputs("pst: recording requires FFmpeg with gdigrab and libx264 on PATH\n", stderr);
    return 1;
  }
  int pathLength = snprintf(path, sizeof path, "file:%s", opts->path);
  if (pathLength < 0 || (size_t)pathLength >= sizeof path) {
    fputs("pst: recording path is too long\n", stderr);
    return 1;
  }

  Box region = opts->region;
  char rate[16], size[32], x[16], y[16];
  snprintf(rate, sizeof rate, "%d", opts->fps);
  char *const input_args[] = {exe,
                              "-hide_banner",
                              "-loglevel",
                              "error",
                              "-nostats",
                              "-stats_period",
                              "0.1",
                              "-progress",
                              "pipe:1",
                              "-stdin",
                              "-y",
                              "-abort_on",
                              "empty_output",
                              "-f",
                              "gdigrab",
                              "-framerate",
                              rate,
                              "-draw_mouse",
                              opts->cursor ? "1" : "0"};
  char *const output_args[] = {"-i",          "desktop", "-an",     "-vf",       "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                               "-c:v",        "libx264", "-preset", "ultrafast", "-tune",
                               "zerolatency", "-crf",    "23",      "-pix_fmt",  "yuv420p",
                               "-f",          "mp4",     path,      NULL};
  char *argv[sizeof input_args / sizeof *input_args + 6 + sizeof output_args / sizeof *output_args];
  memcpy(argv, input_args, sizeof input_args);
  size_t argc = sizeof input_args / sizeof *input_args;
  if (!empty(region)) {
    snprintf(size, sizeof size, "%dx%d", region.w, region.h);
    snprintf(x, sizeof x, "%d", region.x);
    snprintf(y, sizeof y, "%d", region.y);
    argv[argc++] = "-video_size", argv[argc++] = size;
    argv[argc++] = "-offset_x", argv[argc++] = x;
    argv[argc++] = "-offset_y", argv[argc++] = y;
  }
  memcpy(argv + argc, output_args, sizeof output_args);
  if (!imtools_windows_command(command, sizeof command, argv)) {
    fputs("pst: FFmpeg command is too long\n", stderr);
    return 1;
  }

  HANDLE input[2] = {0}, output[2] = {0}, error[2] = {0};
  HANDLE job = CreateJobObjectW(NULL, NULL);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE};
  PROCESS_INFORMATION proc = {0};
  int result = 1;
  if (job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) &&
      recording_pipe(input, 1) && recording_pipe(output, 0) && recording_pipe(error, 0) &&
      imtools_windows_spawn(exe, command, input[0], output[1], error[1], &proc) &&
      AssignProcessToJobObject(job, proc.hProcess)) {
    close_handle(&input[0]);
    close_handle(&output[1]);
    close_handle(&error[1]);
    result = wait_ffmpeg(opts, proc.hProcess, input[1], output[0], error[0]);
  } else {
    fprintf(stderr, "pst: cannot start FFmpeg (Windows error %lu)\n", (unsigned long)GetLastError());
    if (proc.hProcess)
      TerminateProcess(proc.hProcess, 1);
  }
  close_handle(&job);
  if (proc.hProcess)
    WaitForSingleObject(proc.hProcess, 1000);
  close_handle(&proc.hProcess);
  close_handle(&proc.hThread);
  for (int i = 0; i < 2; i++) {
    close_handle(&input[i]);
    close_handle(&output[i]);
    close_handle(&error[i]);
  }
  return result;
}
#endif
