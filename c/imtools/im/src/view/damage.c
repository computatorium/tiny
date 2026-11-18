#include "view.h"

ViewRect view_rect_union(ViewRect a, ViewRect b) {
  if (a.w <= 0 || a.h <= 0)
    return b;
  if (b.w <= 0 || b.h <= 0)
    return a;
  int x = a.x < b.x ? a.x : b.x, y = a.y < b.y ? a.y : b.y;
  int right = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
  int bottom = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
  return (ViewRect){x, y, right - x, bottom - y};
}

int view_rect_overlap(ViewRect a, ViewRect b) {
  return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h &&
         b.y < a.y + a.h;
}

int view_same_notice(const ViewPresentation *a, const ViewPresentation *b) {
  ViewRect r = a->notice, s = b->notice;
  return a->notice_generation == b->notice_generation && a->notice_theme == b->notice_theme && r.x == s.x &&
         r.y == s.y && r.w == s.w && r.h == s.h;
}

static int damage_pair(ViewRect *damage, ViewRect before, ViewRect after) {
  if (view_rect_overlap(before, after)) {
    damage[0] = view_rect_union(before, after);
    return 1;
  }
  int count = 0;
  if (before.w > 0 && before.h > 0)
    damage[count++] = before;
  if (after.w > 0 && after.h > 0)
    damage[count++] = after;
  return count;
}

int view_presentation_damage(const ViewPresentation *shown, const ViewPresentation *next,
                             ViewRect damage[VIEW_DAMAGE_MAX]) {
  if (!next->scene || shown->scene != next->scene || shown->w != next->w || shown->h != next->h ||
      shown->canvas_h != next->canvas_h) {
    damage[0] = (ViewRect){0, 0, next->w, next->h};
    return 1;
  }
  int count = 0;
  ViewRect edited = view_canvas_damage(shown, next);
  if (edited.w > 0 && edited.h > 0)
    damage[count++] = edited;
  if (shown->cursor_size != next->cursor_size || shown->cursor_x != next->cursor_x || shown->cursor_y != next->cursor_y)
    count += damage_pair(damage + count, shown->cursor, next->cursor);
  if (!view_same_notice(shown, next))
    count += damage_pair(damage + count, shown->notice, next->notice);
  if (next->canvas_h < next->h && (shown->shelf != next->shelf || shown->gallery || next->gallery))
    damage[count++] = (ViewRect){0, next->canvas_h, next->w, next->h - next->canvas_h};
  return count;
}
