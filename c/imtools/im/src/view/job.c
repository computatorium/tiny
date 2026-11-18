#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "job.h"
#include <stdatomic.h>
#include <stdlib.h>
#ifdef _WIN32
#include <process.h>
#include <stdint.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

enum { TASK_RUNNING, TASK_READY, TASK_DISCARDED };

struct view_task {
  atomic_int state;
  void *argument;
  void (*work)(void *);
  void (*dispose)(void *);
};

static void task_dispose(ViewTask *task) {
  task->dispose(task->argument);
  free(task);
}

#ifdef _WIN32
static unsigned __stdcall task_worker(void *argument) {
#else
static void *task_worker(void *argument) {
#endif
  ViewTask *task = argument;
  task->work(task->argument);
  int state = TASK_RUNNING;
  if (!atomic_compare_exchange_strong_explicit(&task->state, &state, TASK_READY, memory_order_acq_rel,
                                               memory_order_acquire))
    task_dispose(task);
  return 0;
}

static int task_launch(ViewTask *task) {
#ifdef _WIN32
  uintptr_t thread = _beginthreadex(NULL, 0, task_worker, task, 0, NULL);
  if (!thread)
    return 0;
  CloseHandle((HANDLE)thread);
  return 1;
#else
  pthread_attr_t attributes;
  if (pthread_attr_init(&attributes))
    return 0;
  pthread_t thread;
  int started = !pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) &&
                !pthread_create(&thread, &attributes, task_worker, task);
  pthread_attr_destroy(&attributes);
  return started;
#endif
}

ViewTask *view_task_start(void *argument, void (*work)(void *), void (*dispose)(void *)) {
  if (!argument || !work || !dispose)
    return NULL;
  ViewTask *task = malloc(sizeof *task);
  if (!task)
    return NULL;
  atomic_init(&task->state, TASK_RUNNING);
  task->argument = argument;
  task->work = work;
  task->dispose = dispose;
  if (!task_launch(task)) {
    free(task);
    return NULL;
  }
  return task;
}

int view_task_ready(const ViewTask *task) {
  return task && atomic_load_explicit(&task->state, memory_order_acquire) == TASK_READY;
}

void *view_task_take(ViewTask **slot) {
  ViewTask *task = *slot;
  if (!view_task_ready(task))
    return NULL;
  void *argument = task->argument;
  *slot = NULL;
  free(task);
  return argument;
}

void view_task_discard(ViewTask **slot) {
  ViewTask *task = *slot;
  *slot = NULL;
  if (task && atomic_exchange_explicit(&task->state, TASK_DISCARDED, memory_order_acq_rel) == TASK_READY)
    task_dispose(task);
}
