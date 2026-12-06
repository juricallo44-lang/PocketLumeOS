#include "MessagesApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "ChatService.h"
#include "Keyboard.h"
#include "MessageStores.h"
#include "Notifications.h"
#include "Settings.h"
#include "SipService.h"
#include "TimeService.h"
#include "Toast.h"
#include "os_logic/misc.h"
#include "os_logic/sip.h"

namespace {
constexpr int kLoad = 60;
constexpr int kBubbles = 120;
constexpr int kPeers = 8;
constexpr int kPick = ContactsStore::kMax + kPeers + 1;
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

bool macSet(const uint8_t m[6]) {
  for (int i = 0; i < 6; ++i)
    if (m[i]) return true;
  return false;
}

void fmtClock(time_t t, char *out, size_t cap) {
  struct tm tm;
  localtime_r(&t, &tm);
  strftime(out, cap, Settings::get().h24 ? "%H:%M" : "%I:%M %p", &tm);
}

// "14:03" today, "Mon" this week, "05/12" otherwise
void fmtShort(time_t t, char *out, size_t cap) {
  time_t now = TimeService::now();
  if (Kit::dayStart(t) == Kit::dayStart(now)) {
    fmtClock(t, out, cap);
    return;
  }
  struct tm tm;
  localtime_r(&t, &tm);
  strftime(out, cap, now - t < 6 * 86400 ? "%a" : "%d/%m", &tm);
}

// display name for a peer: contact > nickname > MAC
void nameFor(const uint8_t mac[6], const char *nick, char *out, size_t cap) {
  if (macIsBroadcast(mac)) {
    strlcpy(out, "Broadcast", cap);
    return;
  }
  Contact c;
  PeerInfo p;
  if (ContactsStore::findByMac(mac, c)) strlcpy(out, c.name, cap);
  else if (nick && nick[0]) strlcpy(out, nick, cap);
  else if (ChatService::peerByMac(mac, p) && p.nick[0]) strlcpy(out, p.nick, cap);
  else {
    char s[18];
    macToStr(mac, s);
    strlcpy(out, s, cap);
  }
}

class MessagesApp : public AppBase {
public:
  ~MessagesApp() override {
    if (msgs_) heap_caps_free(msgs_);
    if (sipMsgs_) heap_caps_free(sipMsgs_);
  }
  AppId id() const override { return AppId::Messages; }
  const char *title() const override { return "Messages"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    root_ = root;
    msgs_ = static_cast<ChatMessage *>(heap_caps_calloc(kLoad, sizeof(ChatMessage), MALLOC_CAP_SPIRAM));
    sipMsgs_ = static_cast<SipChatMsg *>(heap_caps_calloc(kLoad, sizeof(SipChatMsg), MALLOC_CAP_SPIRAM));
    hdr_ = Ui::header(root, "Messages", LV_SYMBOL_EDIT, [](void *ud) { static_cast<MessagesApp *>(ud)->newMessage(); }, this);
    body_ = Ui::body(root);
    peerTimer_ = lv_timer_create([](lv_timer_t *t) { static_cast<MessagesApp *>(t->user_data)->onPeerTick(); }, 10000, this);
    showThreads();
    handleIntent(in);
  }

  void onIntent(const Intent &in) override { handleIntent(in); }

  void onResume() override {
    NotificationCenter::clearApp("Messages");
    if (conv_) {
      if (isSip_) SipChatStore::markRead(curSip_);
      else ChatStore::markRead(cur_);
      reloadConversation();
    } else {
      showThreads();
    }
  }

  void onDestroy() override {
    if (peerTimer_) lv_timer_del(peerTimer_);
    peerTimer_ = nullptr;
    lv_async_call_cancel(asyncThreads, this);
    lv_async_call_cancel(asyncReload, this);
  }

  bool onBack() override {
    if (!conv_) return false;
    closeConversation();
    return true;
  }

  void onEvent(const UiEvent &ev) override {
    switch (ev.type) {
    case EventType::ChatMessage: {
      const ChatMessage *m = static_cast<const ChatMessage *>(ev.payload);
      if (!m) return;
      if (conv_ && !isSip_ && inThisThread(*m)) {
        ChatStore::markRead(cur_);
        addBubble(*m);
        scrollToEnd();
      } else if (!conv_) {
        lv_async_call(asyncThreads, this);
      }
      break;
    }
    case EventType::ChatAck: {
      const uint8_t *mac = static_cast<const uint8_t *>(ev.payload);
      if (!conv_ || isSip_ || !mac || memcmp(mac, cur_, 6)) return;
      for (int i = 0; i < nBub_; ++i)
        if (bubSeq_[i] == (uint32_t)ev.i0) setTick(i, ev.i1 ? 1 : 2);
      break;
    }
    case EventType::SipMessage: {
      const SipService::TextMsg *m = static_cast<const SipService::TextMsg *>(ev.payload);
      if (!m) return;
      if (conv_ && isSip_ && !strcasecmp(m->peerUri, curSip_)) {
        SipChatStore::markRead(curSip_);
        if (nBub_ == 0) lv_obj_clean(list_);
        ChatMessage cm{};
        cm.seq = m->seq;
        cm.ts = m->ts;
        cm.outgoing = false;
        cm.state = 1;
        addBubble(cm, m->text);
        scrollToEnd();
      } else if (!conv_) {
        lv_async_call(asyncThreads, this);
      }
      break;
    }
    case EventType::SipMsgAck: {
      const char *uri = static_cast<const char *>(ev.payload);
      if (!conv_ || !isSip_ || !uri || strcasecmp(uri, curSip_)) return;
      for (int i = 0; i < nBub_; ++i)
        if (bubSeq_[i] == ev.requestId) setTick(i, ev.i0 ? 1 : 2);
      break;
    }
    case EventType::SipRegState:
      if (conv_ && isSip_) updateConvStatus();
      break;
    case EventType::PeerSeen:
      if (!conv_) refreshPeers();
      else updateConvStatus();
      break;
    default: break;
    }
  }

private:
  struct Ctx {
    MessagesApp *app;
    int idx;
  };

  lv_obj_t *root_ = nullptr;
  Ui::Header hdr_{};
  lv_obj_t *body_ = nullptr;
  lv_obj_t *peersRow_ = nullptr;
  lv_timer_t *peerTimer_ = nullptr;
  ChatMessage *msgs_ = nullptr;
  SipChatMsg *sipMsgs_ = nullptr;

  // threads view
  uint8_t tmac_[ChatStore::kMaxThreads + 1][6] = {};
  Ctx tctx_[ChatStore::kMaxThreads + 1] = {};
  char tsip_[SipChatStore::kMaxThreads][128] = {};
  Ctx tsipCtx_[SipChatStore::kMaxThreads] = {};
  uint8_t pmac_[kPeers][6] = {};
  char pnick_[kPeers][17] = {};
  Ctx pctx_[kPeers] = {};
  int menuIdx_ = -1;

  // picker (new message / share)
  uint8_t pickMac_[kPick][6] = {};
  Ctx pickCtx_[kPick] = {};
  char pickSip_[16][128] = {};
  Ctx pickSipCtx_[16] = {};
  char share_[256] = {0};

  // conversation
  lv_obj_t *conv_ = nullptr;
  lv_obj_t *convStatus_ = nullptr;
  lv_obj_t *list_ = nullptr;
  lv_obj_t *input_ = nullptr;
  bool isSip_ = false;
  char curSip_[128] = {0};
  uint8_t cur_[6] = {0};
  char curName_[40] = {0};
  int64_t lastDay_ = -1;
  int nBub_ = 0;
  uint32_t bubSeq_[kBubbles] = {};
  lv_obj_t *bubTick_[kBubbles] = {};
  lv_obj_t *bubObj_[kBubbles] = {};
  char bubTime_[kBubbles][12] = {};
  Ctx bctx_[kBubbles] = {};

  static void asyncThreads(void *ud) {
    auto *self = static_cast<MessagesApp *>(ud);
    if (!self->conv_) self->showThreads();
  }
  static void asyncReload(void *ud) {
    auto *self = static_cast<MessagesApp *>(ud);
    if (self->conv_) self->reloadConversation();
  }

  void handleIntent(const Intent &in) {
    if (intentIs(in, "thread")) {
      uint8_t mac[6];
      if (!parseMacStr(in.str, mac)) {
        Toast::show(ToastKind::Error, "Invalid device address");
        return;
      }
      openConversation(mac, nullptr);
    } else if (intentIs(in, "share")) {
      strlcpy(share_, in.str, sizeof(share_));
      if (conv_) closeConversation();
      pickRecipient("Share to");
    }
  }

  bool inThisThread(const ChatMessage &m) const {
    if (macIsBroadcast(cur_)) return m.broadcast;
    return !m.broadcast && !memcmp(m.mac, cur_, 6);
  }

  // ------------------------------------------------------------ threads list
  void showThreads() {
    lv_obj_clean(body_);
    peersRow_ = nullptr;
    Ui::sectionTitle(body_, "Online now");
    peersRow_ = Ui::row(body_, 8);
    lv_obj_add_flag(peersRow_, LV_OBJ_FLAG_CLICKABLE); // drag-scrollable from its gaps too
    lv_obj_add_flag(peersRow_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(peersRow_, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(peersRow_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(peersRow_, LV_FLEX_FLOW_ROW);
    refreshPeers();

    int ns = SipChatStore::threadCount();
    if (ns > 0) {
      Ui::sectionTitle(body_, "Linphone");
      for (int i = 0; i < ns && i < SipChatStore::kMaxThreads; ++i) {
        SipChatThread st;
        if (SipChatStore::thread(i, st)) sipThreadRow(i, st);
      }
    }

    Ui::sectionTitle(body_, "Conversations");
    int n = ChatStore::threadCount();
    bool haveBroadcast = false;
    int shown = 0;
    // Broadcast room first, always present
    {
      ChatThread bt{};
      for (int i = 0; i < n; ++i) {
        ChatThread t;
        if (ChatStore::thread(i, t) && macIsBroadcast(t.mac)) {
          bt = t;
          haveBroadcast = true;
        }
      }
      if (!haveBroadcast) memcpy(bt.mac, kBroadcast, 6);
      threadRow(shown++, bt, true);
    }
    for (int i = 0; i < n && shown <= ChatStore::kMaxThreads; ++i) {
      ChatThread t;
      if (!ChatStore::thread(i, t) || macIsBroadcast(t.mac)) continue;
      threadRow(shown++, t, false);
    }
    if (shown == 1)
      Ui::labelWrap(body_, "No conversations yet. Devices running PocketlumeOS nearby appear under Online now.", Theme::muted());
  }

  void sipThreadRow(int idx, const SipChatThread &t) {
    strlcpy(tsip_[idx], t.peerUri, sizeof(tsip_[0]));
    tsipCtx_[idx] = Ctx{this, idx};
    char name[48] = "", when[16] = "";
    Contact c;
    if (ContactsStore::findBySip(t.peerUri, c)) strlcpy(name, c.name, sizeof(name));
    else if (t.peerName[0]) strlcpy(name, t.peerName, sizeof(name));
    else oslogic::sipShortAddress(t.peerUri, name, sizeof(name));
    if (t.ts) fmtShort(t.ts, when, sizeof(when));
    Ui::RowOpts o;
    o.icon = IconId::Phone;
    o.subtitle = t.last[0] ? t.last : "Linphone";
    o.right = when;
    o.accentIcon = true;
    lv_obj_t *row = Ui::listRow(
        body_, name, o,
        [](void *ud) {
          auto *ctx = static_cast<Ctx *>(ud);
          ctx->app->openSipConversation(ctx->app->tsip_[ctx->idx], nullptr);
        },
        &tsipCtx_[idx]);
    if (t.unread) {
      lv_obj_t *b = Ui::badge(row, t.unread);
      lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -4, 4);
      lv_obj_add_flag(b, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_set_style_text_color(Ui::rowTitle(row), Theme::pal().accent, 0);
    }
    lv_obj_add_event_cb(
        row,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          auto *ctx = static_cast<Ctx *>(lv_event_get_user_data(e));
          ctx->app->sipThreadMenu(ctx->idx);
        },
        LV_EVENT_LONG_PRESSED, &tsipCtx_[idx]);
  }

  void sipThreadMenu(int idx) {
    menuIdx_ = idx;
    static const char *const items[] = {"Open", "Call (Linphone)", "Delete conversation"};
    Ui::actionSheet(
        "Linphone chat", items, 3,
        [](void *ud, int k) {
          auto *self = static_cast<MessagesApp *>(ud);
          const char *uri = self->tsip_[self->menuIdx_];
          if (k == 0) {
            self->openSipConversation(uri, nullptr);
          } else if (k == 1) {
            AppManager::launch(AppId::Phone, makeIntent("sip_call", uri));
          } else {
            Ui::confirm(
                "Delete conversation", "Delete every message in this Linphone chat?", "Delete",
                [](void *u) {
                  auto *s = static_cast<MessagesApp *>(u);
                  SipChatStore::removeThread(s->tsip_[s->menuIdx_]);
                  lv_async_call(asyncThreads, s);
                },
                self, true);
          }
        },
        this);
  }

  void threadRow(int idx, const ChatThread &t, bool broadcast) {
    memcpy(tmac_[idx], t.mac, 6);
    tctx_[idx] = Ctx{this, idx};
    char name[40], when[16] = "", sub[64];
    nameFor(t.mac, t.nick, name, sizeof(name));
    if (t.ts) fmtShort(t.ts, when, sizeof(when));
    if (t.last[0]) strlcpy(sub, t.last, sizeof(sub));
    else strlcpy(sub, broadcast ? "Message everyone nearby" : "", sizeof(sub));
    Ui::RowOpts o;
    if (broadcast) o.symbol = LV_SYMBOL_WIFI;
    else o.icon = IconId::Person;
    o.subtitle = sub;
    o.right = when;
    o.accentIcon = broadcast;
    lv_obj_t *row = Ui::listRow(body_, name, o,
                                [](void *ud) {
                                  auto *c = static_cast<Ctx *>(ud);
                                  c->app->openConversation(c->app->tmac_[c->idx], nullptr);
                                },
                                &tctx_[idx]);
    if (t.unread) {
      lv_obj_t *b = Ui::badge(row, t.unread);
      lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -4, 4);
      lv_obj_add_flag(b, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_set_style_text_color(Ui::rowTitle(row), Theme::pal().accent, 0);
    }
    if (broadcast) return;
    lv_obj_add_event_cb(
        row,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          auto *c = static_cast<Ctx *>(lv_event_get_user_data(e));
          c->app->threadMenu(c->idx);
        },
        LV_EVENT_LONG_PRESSED, &tctx_[idx]);
  }

  void threadMenu(int idx) {
    menuIdx_ = idx;
    static const char *const items[] = {"Open", "Call (intercom)", "Delete conversation"};
    Ui::actionSheet("Conversation", items, 3,
                    [](void *ud, int k) {
                      auto *self = static_cast<MessagesApp *>(ud);
                      const uint8_t *mac = self->tmac_[self->menuIdx_];
                      if (k == 0) {
                        self->openConversation(mac, nullptr);
                      } else if (k == 1) {
                        char hex[13];
                        macToHex(mac, hex);
                        AppManager::launch(AppId::Phone, makeIntent("call", hex));
                      } else {
                        Ui::confirm("Delete conversation", "Delete every message in this conversation?", "Delete",
                                    [](void *u) {
                                      auto *s = static_cast<MessagesApp *>(u);
                                      ChatStore::removeThread(s->tmac_[s->menuIdx_]);
                                      lv_async_call(asyncThreads, s);
                                    },
                                    self, true);
                      }
                    },
                    this);
  }

  void refreshPeers() {
    if (!peersRow_) return;
    lv_obj_clean(peersRow_);
    PeerInfo peers[kPeers];
    int n = ChatService::peers(peers, kPeers);
    if (n == 0) {
      Ui::label(peersRow_, ChatService::ready() ? "Nobody nearby right now" : "Radio starting...", Theme::muted());
      return;
    }
    for (int i = 0; i < n; ++i) {
      memcpy(pmac_[i], peers[i].mac, 6);
      strlcpy(pnick_[i], peers[i].nick, sizeof(pnick_[i]));
      pctx_[i] = Ctx{this, i};
      char name[40];
      nameFor(peers[i].mac, peers[i].nick, name, sizeof(name));
      lv_obj_t *chip = Ui::plain(peersRow_);
      lv_obj_set_size(chip, 64, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(chip, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_flex_align(chip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_row(chip, 4, 0);
      lv_obj_add_flag(chip, LV_OBJ_FLAG_CLICKABLE);
      Contact c;
      lv_obj_t *av = Ui::avatar(chip, name, ContactsStore::findByMac(peers[i].mac, c) ? c.color : (uint8_t)(1 + i % 8), 44);
      lv_obj_clear_flag(av, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_t *l = Ui::label(chip, name, Theme::small());
      lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
      lv_obj_set_width(l, 64);
      lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_add_event_cb(
          chip,
          [](lv_event_t *e) {
            auto *c = static_cast<Ctx *>(lv_event_get_user_data(e));
            c->app->openConversation(c->app->pmac_[c->idx], c->app->pnick_[c->idx]);
          },
          LV_EVENT_CLICKED, &pctx_[i]);
    }
  }

  void onPeerTick() {
    if (conv_) updateConvStatus();
    else refreshPeers();
  }

  // ------------------------------------------------------------ recipient picker
  void newMessage() {
    share_[0] = 0;
    pickRecipient("New message");
  }

  void pickRecipient(const char *title) {
    lv_obj_t *col = Ui::sheet(title, 400);
    int k = 0;
    auto add = [&](const uint8_t mac[6], const char *name, const char *sub, bool bc) {
      if (k >= kPick) return;
      for (int j = 0; j < k; ++j)
        if (!memcmp(pickMac_[j], mac, 6)) return;
      memcpy(pickMac_[k], mac, 6);
      pickCtx_[k] = Ctx{this, k};
      Ui::RowOpts o;
      if (bc) o.symbol = LV_SYMBOL_WIFI;
      else o.icon = IconId::Person;
      o.subtitle = sub;
      Ui::listRow(col, name, o,
                  [](void *ud) {
                    auto *c = static_cast<Ctx *>(ud);
                    uint8_t mac[6];
                    memcpy(mac, c->app->pickMac_[c->idx], 6);
                    Ui::closeModal();
                    c->app->openConversation(mac, nullptr);
                  },
                  &pickCtx_[k]);
      ++k;
    };
    add(kBroadcast, "Broadcast", "Everyone nearby", true);
    PeerInfo peers[kPeers];
    int n = ChatService::peers(peers, kPeers);
    for (int i = 0; i < n; ++i) {
      char name[40];
      nameFor(peers[i].mac, peers[i].nick, name, sizeof(name));
      add(peers[i].mac, name, "Online now", false);
    }
    int nc = ContactsStore::count();
    for (int i = 0; i < nc; ++i) {
      Contact c;
      if (!ContactsStore::get(i, c) || !macSet(c.mac)) continue;
      char s[18];
      macToStr(c.mac, s);
      add(c.mac, c.name, s, false);
    }
    int ks = 0;
    for (int i = 0; i < nc && ks < 16; ++i) {
      Contact c;
      if (!ContactsStore::get(i, c) || !c.sip[0]) continue;
      SipService::Account a = SipService::account();
      char uri[128];
      if (!oslogic::sipNormalizeTarget(c.sip, a.server, uri, sizeof(uri))) continue;
      strlcpy(pickSip_[ks], uri, sizeof(pickSip_[0]));
      pickSipCtx_[ks] = Ctx{this, ks};
      Ui::RowOpts o;
      o.icon = IconId::Phone;
      o.accentIcon = true;
      o.subtitle = c.sip;
      Ui::listRow(
          col, c.name, o,
          [](void *ud) {
            auto *ctx = static_cast<Ctx *>(ud);
            char u[128];
            strlcpy(u, ctx->app->pickSip_[ctx->idx], sizeof(u));
            Ui::closeModal();
            ctx->app->openSipConversation(u, nullptr);
          },
          &pickSipCtx_[ks]);
      ++ks;
    }
    Ui::button(
        col, "Text a Linphone user", true,
        [](void *ud) {
          Ui::closeModal();
          Ui::prompt(
              "Linphone username or SIP address", "", "Chat",
              [](void *u, const char *text) {
                SipService::Account a = SipService::account();
                char uri[128];
                if (!oslogic::sipNormalizeTarget(text, a.server, uri, sizeof(uri))) {
                  Toast::show(ToastKind::Error, "Enter a username or user@sip.linphone.org");
                  return;
                }
                static_cast<MessagesApp *>(u)->openSipConversation(uri, nullptr);
              },
              ud);
        },
        this);
    Ui::button(col, "Enter device address", false,
               [](void *ud) {
                 Ui::closeModal();
                 Ui::prompt("Device address", "", "Open",
                            [](void *u, const char *text) {
                              uint8_t mac[6];
                              if (!parseMacStr(text, mac) || macIsBroadcast(mac) || !macSet(mac)) {
                                Toast::show(ToastKind::Error, "Use the form A1:B2:C3:D4:E5:F6");
                                return;
                              }
                              static_cast<MessagesApp *>(u)->openConversation(mac, nullptr);
                            },
                            ud);
               },
               this);
  }

  // ------------------------------------------------------------ conversation
  void openSipConversation(const char *uri, const char *name) {
    if (conv_) closeConversation();
    isSip_ = true;
    strlcpy(curSip_, uri, sizeof(curSip_));
    memset(cur_, 0, sizeof(cur_));
    Contact c;
    if (ContactsStore::findBySip(uri, c)) strlcpy(curName_, c.name, sizeof(curName_));
    else if (name && name[0]) strlcpy(curName_, name, sizeof(curName_));
    else oslogic::sipShortAddress(uri, curName_, sizeof(curName_));
    SipChatStore::markRead(curSip_);
    buildConvUi("Linphone message");
  }

  void openConversation(const uint8_t mac[6], const char *nick) {
    if (conv_) closeConversation();
    isSip_ = false;
    curSip_[0] = 0;
    memcpy(cur_, mac, 6);
    nameFor(mac, nick, curName_, sizeof(curName_));
    ChatStore::markRead(cur_);
    buildConvUi(macIsBroadcast(mac) ? "Message everyone" : "Message");
  }

  void buildConvUi(const char *placeholder) {
    lv_label_set_text(hdr_.title, curName_);
    if (hdr_.action) lv_obj_add_flag(hdr_.action, LV_OBJ_FLAG_HIDDEN);
    NotificationCenter::clearApp("Messages");

    conv_ = Ui::plain(root_);
    lv_obj_add_style(conv_, Theme::screen(), 0);
    lv_obj_set_pos(conv_, 0, Ui::kHeaderH);
    lv_obj_set_size(conv_, lv_obj_get_width(root_), lv_obj_get_height(root_) - Ui::kHeaderH);
    lv_obj_set_flex_flow(conv_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_bottom(conv_, 6, 0);
    lv_obj_set_style_pad_row(conv_, 4, 0);
    convStatus_ = Ui::label(conv_, "", Theme::small());
    lv_obj_set_width(convStatus_, lv_pct(100));
    lv_obj_set_style_text_align(convStatus_, LV_TEXT_ALIGN_CENTER, 0);
    list_ = Ui::column(conv_, 6);
    lv_obj_set_width(list_, lv_pct(100));
    lv_obj_set_flex_grow(list_, 1);
    lv_obj_t *bar = Ui::row(conv_, 6);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    input_ = Ui::input(bar, placeholder, Ui::InputKind::Text, isSip_ ? 500 : 200);
    lv_textarea_set_one_line(input_, true);
    lv_obj_set_flex_grow(input_, 1);
    lv_obj_set_width(input_, 10);
    Ui::onInputDone(input_, [](void *ud) { static_cast<MessagesApp *>(ud)->send(); }, this);
    KIT_EVENT(input_, MessagesApp, onInputFocus, LV_EVENT_FOCUSED);
    KIT_EVENT(input_, MessagesApp, onInputFocus, LV_EVENT_DEFOCUSED);
    Ui::iconButton(bar, LV_SYMBOL_RIGHT, [](void *ud) { static_cast<MessagesApp *>(ud)->send(); }, this, 44);
    if (share_[0]) {
      lv_textarea_set_text(input_, share_);
      share_[0] = 0;
    }
    reloadConversation();
    updateConvStatus();
  }

  // keep the input row above the on-screen keyboard
  void onInputFocus(lv_event_t *e) {
    if (!conv_) return;
    lv_coord_t full = lv_obj_get_height(root_) - Ui::kHeaderH;
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      lv_area_t a;
      lv_obj_get_coords(root_, &a);
      lv_coord_t overlap = a.y2 + 1 - (LV_VER_RES - Keyboard::kHeight);
      if (overlap > 0) lv_obj_set_height(conv_, full - overlap);
    } else {
      lv_obj_set_height(conv_, full);
    }
    lv_obj_update_layout(conv_);
    scrollToEnd();
  }

  void closeConversation() {
    if (!conv_) return;
    Keyboard::hide();
    lv_obj_del(conv_);
    conv_ = convStatus_ = list_ = input_ = nullptr;
    nBub_ = 0;
    lv_label_set_text(hdr_.title, "Messages");
    if (hdr_.action) lv_obj_clear_flag(hdr_.action, LV_OBJ_FLAG_HIDDEN);
    showThreads();
  }

  void updateConvStatus() {
    if (!convStatus_) return;
    char s[96];
    if (isSip_) {
      char reg[48];
      SipService::regStatusText(reg, sizeof(reg));
      snprintf(s, sizeof(s), "Linphone  \xE2\x80\xA2  %s",
               SipService::regState() == SipService::RegState::Registered ? "Online" : reg);
    } else if (macIsBroadcast(cur_)) {
      PeerInfo peers[kPeers];
      int n = ChatService::peers(peers, kPeers);
      snprintf(s, sizeof(s), "Everyone nearby  \xE2\x80\xA2  %d online", n);
    } else {
      PeerInfo p;
      char mac[18];
      macToStr(cur_, mac);
      if (ChatService::peerByMac(cur_, p))
        snprintf(s, sizeof(s), "Online via %s  \xE2\x80\xA2  %d dBm", p.via ? "Wi-Fi LAN" : "ESP-NOW", (int)p.rssi);
      else snprintf(s, sizeof(s), "Offline  \xE2\x80\xA2  %s", mac);
    }
    lv_label_set_text(convStatus_, s);
  }

  void reloadConversation() {
    if (!list_) return;
    lv_obj_clean(list_);
    nBub_ = 0;
    lastDay_ = -1;
    if (isSip_) {
      int n = sipMsgs_ ? SipChatStore::load(curSip_, sipMsgs_, kLoad) : 0;
      if (n == 0) Ui::labelWrap(list_, "No Linphone messages yet. Say hello!", Theme::muted());
      for (int i = 0; i < n; ++i) {
        ChatMessage cm{};
        cm.seq = sipMsgs_[i].seq;
        cm.ts = sipMsgs_[i].ts;
        cm.outgoing = sipMsgs_[i].outgoing;
        cm.state = sipMsgs_[i].state;
        addBubble(cm, sipMsgs_[i].text);
      }
    } else {
      int n = msgs_ ? ChatStore::load(cur_, msgs_, kLoad) : 0;
      if (n == 0) {
        Ui::labelWrap(list_, macIsBroadcast(cur_) ? "Messages here reach every PocketlumeOS device in range."
                                                 : "No messages yet. Say hello!",
                      Theme::muted());
      }
      for (int i = 0; i < n; ++i) addBubble(msgs_[i]);
    }
    lv_obj_update_layout(list_);
    scrollToEnd();
  }

  void scrollToEnd() {
    if (!list_) return;
    lv_obj_update_layout(list_);
    lv_obj_scroll_to_y(list_, LV_COORD_MAX, LV_ANIM_OFF);
  }

  void addBubble(const ChatMessage &m, const char *textOverride = nullptr) {
    if (nBub_ >= kBubbles) {
      lv_async_call(asyncReload, this);
      return;
    }
    time_t ts = (time_t)m.ts;
    int64_t day = (int64_t)(Kit::dayStart(ts) / 86400);
    if (day != lastDay_) {
      lastDay_ = day;
      char d[32];
      struct tm tm;
      localtime_r(&ts, &tm);
      strftime(d, sizeof(d), "%a %d %b %Y", &tm);
      lv_obj_t *sep = Ui::label(list_, d, Theme::small());
      lv_obj_set_width(sep, lv_pct(100));
      lv_obj_set_style_text_align(sep, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_t *line = Ui::row(list_, 0);
    lv_obj_set_flex_align(line, m.outgoing ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_t *b = lv_obj_create(line);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, m.outgoing ? Theme::accent() : Theme::tile(), 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_pad_all(b, 8, 0);
    lv_obj_set_style_pad_row(b, 2, 0);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(b, 236, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    if (m.broadcast && !m.outgoing) {
      char who[40];
      nameFor(m.mac, m.nick, who, sizeof(who));
      lv_obj_t *w = Ui::label(b, who, Theme::small());
      lv_obj_set_style_text_color(w, Theme::pal().accent, 0);
    }
    const char *bodyTxt = textOverride ? textOverride : m.text;
    lv_obj_t *t = Ui::label(b, bodyTxt);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_point_t sz;
    lv_txt_get_size(&sz, bodyTxt, lv_obj_get_style_text_font(t, 0),
                    lv_obj_get_style_text_letter_space(t, 0), lv_obj_get_style_text_line_space(t, 0),
                    LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_coord_t maxW = 220;
    lv_obj_set_width(t, sz.x + 2 < maxW ? sz.x + 2 : maxW);
    if (m.outgoing) lv_obj_set_style_text_color(t, Theme::pal().ink, 0);
    char meta[12];
    fmtClock(ts, meta, sizeof(meta));
    lv_obj_t *tick = Ui::label(b, meta, Theme::small());
    lv_obj_set_style_text_font(tick, Theme::font12(), 0);
    if (m.outgoing) lv_obj_set_style_text_color(tick, Theme::pal().ink, 0);
    lv_obj_set_style_align(tick, LV_ALIGN_RIGHT_MID, 0);
    int i = nBub_++;
    strlcpy(bubTime_[i], meta, sizeof(bubTime_[i]));
    bubSeq_[i] = m.outgoing ? m.seq : 0;
    bubTick_[i] = tick;
    bubObj_[i] = b;
    if (m.outgoing) setTick(i, m.broadcast && m.state == 0 ? 1 : m.state);
  }

  void setTick(int i, uint8_t state) {
    lv_obj_t *tick = bubTick_[i];
    if (!tick) return;
    const char *base = bubTime_[i];
    char out[48];
    if (state == 2) snprintf(out, sizeof(out), "%s  " LV_SYMBOL_CLOSE " Failed - tap to retry", base);
    else if (state == 1) snprintf(out, sizeof(out), "%s  " LV_SYMBOL_OK, base);
    else snprintf(out, sizeof(out), "%s  " LV_SYMBOL_REFRESH, base);
    lv_label_set_text(tick, out);
    if (state == 2 && !lv_obj_has_flag(bubObj_[i], LV_OBJ_FLAG_CLICKABLE)) {
      lv_obj_add_flag(bubObj_[i], LV_OBJ_FLAG_CLICKABLE);
      bctx_[i] = Ctx{this, i};
      lv_obj_add_event_cb(
          bubObj_[i],
          [](lv_event_t *e) {
            auto *c = static_cast<Ctx *>(lv_event_get_user_data(e));
            c->app->retry(c->idx);
          },
          LV_EVENT_CLICKED, &bctx_[i]);
    }
  }

  void retry(int i) {
    if (i < 0 || i >= nBub_ || !bubObj_[i]) return;
    // the text label is the first label child that is not the sender line
    uint32_t cnt = lv_obj_get_child_cnt(bubObj_[i]);
    if (cnt < 2) return;
    lv_obj_t *t = lv_obj_get_child(bubObj_[i], (int32_t)cnt - 2);
    char text[512];
    strlcpy(text, lv_label_get_text(t), sizeof(text));
    if (isSip_) {
      char why[96] = "";
      if (!SipService::sendMessage(curSip_, text, why, sizeof(why))) Toast::show(ToastKind::Error, why);
    } else {
      ChatService::sendText(cur_, text);
    }
    lv_async_call(asyncReload, this);
  }

  void send() {
    if (!input_) return;
    char text[512];
    strlcpy(text, lv_textarea_get_text(input_), sizeof(text));
    size_t l = strlen(text);
    while (l && text[l - 1] == ' ') text[--l] = 0;
    if (!l) return;
    if (isSip_) {
      char why[96] = "";
      uint32_t seq = SipService::sendMessage(curSip_, text, why, sizeof(why));
      if (!seq) {
        Toast::show(ToastKind::Error, why[0] ? why : "Could not send Linphone message");
        return;
      }
      lv_textarea_set_text(input_, "");
      if (nBub_ == 0) lv_obj_clean(list_);
      ChatMessage m{};
      m.seq = seq;
      m.ts = (uint32_t)TimeService::now();
      m.outgoing = true;
      m.state = 0;
      char clean[512];
      oslogic::sanitizeText(text, clean, sizeof(clean));
      addBubble(m, clean);
      scrollToEnd();
      return;
    }
    if (!ChatService::ready()) {
      Toast::show(ToastKind::Error, "Radio is not ready yet");
      return;
    }
    uint32_t seq = ChatService::sendText(cur_, text);
    lv_textarea_set_text(input_, "");
    if (nBub_ == 0) lv_obj_clean(list_); // drop the empty-state hint
    ChatMessage m{};
    memcpy(m.mac, cur_, 6);
    m.seq = seq;
    m.ts = (uint32_t)TimeService::now();
    m.broadcast = macIsBroadcast(cur_);
    m.outgoing = true;
    m.state = 0;
    oslogic::sanitizeText(text, m.text, sizeof(m.text));
    addBubble(m);
    scrollToEnd();
  }
};
} // namespace

AppBase *createMessagesApp() { return new (std::nothrow) MessagesApp(); }
