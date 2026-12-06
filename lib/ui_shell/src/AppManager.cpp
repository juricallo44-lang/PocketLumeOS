#include "AppManager.h"

#include <string.h>

#include "Keyboard.h"
#include "Log.h"
#include "NetService.h"
#include "Theme.h"
#include "Widgets.h"

Intent makeIntent(const char *action, const char *str, int32_t i0) {
  Intent in;
  in.action = action;
  if (str) strlcpy(in.str, str, sizeof(in.str));
  in.i0 = i0;
  return in;
}

bool intentIs(const Intent &in, const char *action) { return in.action && action && !strcmp(in.action, action); }

uint32_t AppBase::netGet(const char *url, ParseKind kind, uint32_t maxBytes) {
  uint32_t id = NetService::get(url, kind, maxBytes);
  if (id) AppManager::trackRequest(id, this);
  return id;
}

uint32_t AppBase::netGetAuth(const char *url, const char *authName, const char *authVal, ParseKind kind,
                             uint32_t maxBytes, uint32_t timeoutMs) {
  uint32_t id = NetService::getAuth(url, authName, authVal, kind, maxBytes, timeoutMs);
  if (id) AppManager::trackRequest(id, this);
  return id;
}

uint32_t AppBase::netPostJson(const char *url, const char *authName, const char *authVal, const char *jsonBody,
                              uint32_t maxBytes, uint32_t timeoutMs) {
  uint32_t id = NetService::postJson(url, authName, authVal, jsonBody, maxBytes, timeoutMs);
  if (id) AppManager::trackRequest(id, this);
  return id;
}

uint32_t AppBase::ping(const char *host) {
  uint32_t id = NetService::ping(host);
  if (id) AppManager::trackRequest(id, this);
  return id;
}

void AppBase::track(uint32_t requestId) {
  if (requestId) AppManager::trackRequest(requestId, this);
}

namespace {
struct Slot {
  AppId id;
  AppBase *app;
  lv_obj_t *root;
  uint32_t used;
  lv_img_dsc_t *snap;
  bool fullscreen;
  bool stale; // built with an older theme: recreated on the next open
};

constexpr int kMaxAlive = 4; // the running app + 3 paused
constexpr int kStackMax = 8;
constexpr int kRecentMax = 8;
constexpr int kReqMax = 48;

const AppInfo *s_table = nullptr;
int s_count = 0;
lv_obj_t *s_screen = nullptr;
AppManager::Hooks s_hooks = {};
Slot s_slots[kMaxAlive];
int s_slotCount = 0;
int s_cur = -1;
AppId s_stack[kStackMax];
int s_stackN = 0;
AppId s_recents[kRecentMax];
int s_recentN = 0;
struct Req {
  uint32_t id;
  AppBase *app;
};
Req s_reqs[kReqMax];
int s_reqHead = 0;
bool s_claimed = false;
uint32_t s_tick = 0;

int findSlot(AppId id) {
  for (int i = 0; i < s_slotCount; ++i)
    if (s_slots[i].id == id) return i;
  return -1;
}

bool alive(const AppBase *app) {
  for (int i = 0; i < s_slotCount; ++i)
    if (s_slots[i].app == app) return true;
  return false;
}

void layoutRoot(Slot &s) {
  if (s.fullscreen) {
    lv_obj_set_pos(s.root, 0, 0);
    lv_obj_set_size(s.root, 320, 480);
  } else {
    lv_obj_set_pos(s.root, 0, 28);
    lv_obj_set_size(s.root, 320, 432);
  }
  // apps size their views from the root's coordinates in onCreate, so
  // resolve them now instead of on the next refresh
  lv_obj_update_layout(s.root);
}

void takeSnapshot(Slot &s) {
  if (s.snap) {
    lv_snapshot_free(s.snap);
    s.snap = nullptr;
  }
  if (!s.root || lv_obj_has_flag(s.root, LV_OBJ_FLAG_HIDDEN)) return;
  s.snap = lv_snapshot_take(s.root, LV_IMG_CF_TRUE_COLOR);
}

void pauseSlot(int i, bool snapshot) {
  Slot &s = s_slots[i];
  if (i == s_cur) Ui::closeAllModals(); // modal callbacks point into the app being paused
  if (snapshot) takeSnapshot(s);
  s.app->onPause();
  lv_obj_add_flag(s.root, LV_OBJ_FLAG_HIDDEN);
}

void destroySlot(int i) {
  Slot s = s_slots[i];
  if (i == s_cur) Ui::closeAllModals();
  s.app->onDestroy();
  for (auto &r : s_reqs)
    if (r.app == s.app) r = Req{0, nullptr};
  delete s.app;
  lv_obj_del(s.root);
  if (s.snap) lv_snapshot_free(s.snap);
  for (int j = i; j < s_slotCount - 1; ++j) s_slots[j] = s_slots[j + 1];
  --s_slotCount;
  if (s_cur == i) s_cur = -1;
  else if (s_cur > i) --s_cur;
}

void pushRecent(AppId id) {
  int at = -1;
  for (int i = 0; i < s_recentN; ++i)
    if (s_recents[i] == id) at = i;
  if (at < 0) at = s_recentN < kRecentMax ? s_recentN++ : kRecentMax - 1;
  for (int i = at; i > 0; --i) s_recents[i] = s_recents[i - 1];
  s_recents[0] = id;
}

void animateIn(lv_obj_t *root) {
  lv_obj_set_style_opa(root, LV_OPA_TRANSP, 0);
  lv_obj_fade_in(root, 180, 0);
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, root);
  lv_anim_set_values(&a, 36, 0);
  lv_anim_set_time(&a, 180);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_x(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
  lv_anim_start(&a);
}

void leaveCurrent(bool push) {
  if (s_cur >= 0) {
    if (push) {
      if (s_stackN == kStackMax) {
        for (int i = 1; i < kStackMax; ++i) s_stack[i - 1] = s_stack[i];
        --s_stackN;
      }
      s_stack[s_stackN++] = s_slots[s_cur].id;
    }
    pauseSlot(s_cur, true);
    s_cur = -1;
  } else {
    if (push) s_stackN = 0; // launching from home starts a fresh stack
    if (s_hooks.showHome) s_hooks.showHome(false);
  }
}

void open(AppId id, const Intent &in, bool push) {
  const AppInfo *inf = AppManager::info(id);
  if (!inf) return;
  Keyboard::hide();
  if (s_cur >= 0 && s_slots[s_cur].id == id) {
    if (in.action) s_slots[s_cur].app->onIntent(in);
    return;
  }
  leaveCurrent(push);
  int i = findSlot(id);
  if (i >= 0 && s_slots[i].stale) { // paused under an older theme
    destroySlot(i);
    i = -1;
  }
  if (i >= 0) {
    Slot &s = s_slots[i];
    s_cur = i;
    layoutRoot(s);
    lv_obj_clear_flag(s.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s.root);
    if (in.action) s.app->onIntent(in);
    // chrome first, so an app may override the home bar in onResume
    if (s_hooks.setChrome) s_hooks.setChrome(!s.fullscreen);
    s.app->onResume();
  } else {
    while (s_slotCount >= kMaxAlive) { // destroy the least recently used paused app
      int lru = 0;
      for (int k = 1; k < s_slotCount; ++k)
        if (s_slots[k].used < s_slots[lru].used) lru = k;
      Log::printf("apps: destroying %s (LRU)\n", AppManager::info(s_slots[lru].id)->name);
      destroySlot(lru);
    }
    AppBase *app = inf->factory ? inf->factory() : nullptr;
    if (!app) return;
    Slot s = {};
    s.id = id;
    s.app = app;
    s.root = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s.root);
    lv_obj_add_style(s.root, Theme::screen(), 0);
    lv_obj_clear_flag(s.root, LV_OBJ_FLAG_SCROLLABLE);
    s.fullscreen = false;
    layoutRoot(s);
    s_slots[s_slotCount] = s;
    s_cur = s_slotCount++;
    app->onCreate(s.root, in);
    if (s_hooks.setChrome) s_hooks.setChrome(!s_slots[s_cur].fullscreen);
    app->onResume();
  }
  Slot &cur = s_slots[s_cur];
  cur.used = ++s_tick;
  animateIn(cur.root);
  pushRecent(id);
}
} // namespace

namespace AppManager {

void begin(const AppInfo *table, int count, lv_obj_t *screen, const Hooks &hooks) {
  s_table = table;
  s_count = count;
  s_screen = screen;
  s_hooks = hooks;
}

int count() { return s_count; }
const AppInfo *at(int idx) { return (idx >= 0 && idx < s_count) ? &s_table[idx] : nullptr; }

const AppInfo *info(AppId id) {
  for (int i = 0; i < s_count; ++i)
    if (s_table[i].id == id) return &s_table[i];
  return nullptr;
}

void launch(AppId id, const Intent &in) { open(id, in, true); }

void back() {
  if (Ui::modalOpen()) {
    Ui::closeModal();
    return;
  }
  if (Keyboard::visible()) {
    Keyboard::hide();
    return;
  }
  if (s_cur < 0) return;
  if (s_slots[s_cur].app->onBack()) return;
  AppId curId = s_slots[s_cur].id;
  while (s_stackN > 0) {
    AppId prev = s_stack[--s_stackN];
    if (prev == curId) continue;
    open(prev, Intent(), false);
    return;
  }
  goHome();
}

void goHome() {
  Keyboard::hide();
  if (s_cur >= 0) {
    pauseSlot(s_cur, true);
    s_cur = -1;
  }
  s_stackN = 0;
  if (s_hooks.setChrome) s_hooks.setChrome(true);
  if (s_hooks.showHome) s_hooks.showHome(true);
}

bool atHome() { return s_cur < 0; }
AppBase *current() { return s_cur >= 0 ? s_slots[s_cur].app : nullptr; }
AppId currentId() { return s_cur >= 0 ? s_slots[s_cur].id : AppId::Count; }

int recents(AppId *out, int max) {
  int n = s_recentN < max ? s_recentN : max;
  for (int i = 0; i < n; ++i) out[i] = s_recents[i];
  return n;
}

void closeRecent(AppId id) {
  int i = findSlot(id);
  if (i >= 0) {
    bool wasCurrent = i == s_cur;
    if (wasCurrent) {
      pauseSlot(i, false);
      s_cur = -1;
    }
    destroySlot(i);
    if (wasCurrent) goHome();
  }
  int o = 0;
  for (int k = 0; k < s_recentN; ++k)
    if (s_recents[k] != id) s_recents[o++] = s_recents[k];
  s_recentN = o;
  o = 0;
  for (int k = 0; k < s_stackN; ++k)
    if (s_stack[k] != id) s_stack[o++] = s_stack[k];
  s_stackN = o;
}

void closeAllRecents() {
  while (s_recentN > 0) closeRecent(s_recents[0]);
}

const lv_img_dsc_t *snapshot(AppId id) {
  int i = findSlot(id);
  return i >= 0 ? s_slots[i].snap : nullptr;
}

void setFullscreen(bool on) {
  if (s_cur < 0) return;
  Slot &s = s_slots[s_cur];
  s.fullscreen = on;
  layoutRoot(s);
  if (s_hooks.setChrome) s_hooks.setChrome(!on);
}

bool fullscreen() { return s_cur >= 0 && s_slots[s_cur].fullscreen; }

void themeChanged() {
  for (int i = 0; i < s_slotCount; ++i)
    if (i != s_cur) s_slots[i].stale = true;
  if (s_cur < 0 || s_slots[s_cur].app->onThemeChanged()) return;
  // recreate the visible app outside the event that switched the theme
  lv_async_call(
      [](void *) {
        if (s_cur < 0) return;
        AppId id = s_slots[s_cur].id;
        pauseSlot(s_cur, false); // apps autosave in onPause
        destroySlot(s_cur);
        open(id, Intent(), false);
      },
      nullptr);
}

void trackRequest(uint32_t requestId, AppBase *app) {
  s_reqs[s_reqHead] = Req{requestId, app};
  s_reqHead = (s_reqHead + 1) % kReqMax;
}

void claimPayload() { s_claimed = true; }

void dispatch(UiEvent &ev) {
  s_claimed = false;
  if (ev.requestId) {
    for (auto &r : s_reqs) {
      if (r.id != ev.requestId || !r.app) continue;
      AppBase *app = r.app;
      bool final = ev.type != EventType::FsProgress;
      if (final) r = Req{0, nullptr};
      if (alive(app)) app->onEvent(ev);
      break;
    }
  } else {
    // broadcast: current app first, then paused ones (they refresh on resume)
    if (s_cur >= 0) s_slots[s_cur].app->onEvent(ev);
    for (int i = 0; i < s_slotCount && !s_claimed; ++i)
      if (i != s_cur) s_slots[i].app->onEvent(ev);
  }
  if (!s_claimed) EventBus::release(ev);
}

void pauseCurrent() {
  if (s_cur >= 0) s_slots[s_cur].app->onPause();
}

void resumeCurrent() {
  if (s_cur >= 0) s_slots[s_cur].app->onResume();
}

} // namespace AppManager
