#ifndef IM_VIEW_JOB_H
#define IM_VIEW_JOB_H

typedef struct view_task ViewTask;

// On success the task owns the argument and passes it to work.
ViewTask *view_task_start(void *argument, void (*work)(void *), void (*dispose)(void *));
// The owning thread polls, takes, or discards its task.
int view_task_ready(const ViewTask *task);
// Taking a ready task transfers its argument to the caller. A pending task stays in place.
void *view_task_take(ViewTask **task);
// Discard relinquishes ownership immediately. The worker may finish the work and dispose of the argument.
void view_task_discard(ViewTask **task);

#endif
