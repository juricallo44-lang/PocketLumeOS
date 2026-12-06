#include "CameraApp.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "CameraLink.h"
#include "MessageStores.h"
#include "NetService.h"
#include "Settings.h"
#include "SystemState.h"
#include "TimeService.h"
#include "Toast.h"
#include "os_logic/qr.h"

namespace {
constexpr lv_coord_t kQrSize = 220;
constexpr lv_coord_t kQuiet = 16;
constexpr size_t kPayloadMax = 600;
const char *const kTabNames[2] = {"Generate", "Viewfinder"};
const char *const kTypeNames[4] = {"Wi-Fi", "URL", "Text", "Contact"};

// Escape \ ; , : " for WIFI: and MECARD: payloads.
void appendEscaped(char *out, size_t cap, const char *val) {
  size_t n = strlen(out);
  for (const char *p = val; *p && n + 2 < cap; ++p) {
    if (*p == ';' || *p == ':' || *p == ',' || *p == '\\' || *p == '"') out[n++] = '\\';
    out[n++] = *p;
  }
  out[n] = 0;
}

void wipeStr(char *p, size_t n) { // Wi-Fi passwords from QR codes do not linger in memory
  volatile char *v = p;
  while (n--) *v++ = 0;
}

void mecardField(char *out, size_t cap, const char *key, const char *val) {
  if (!val || !val[0]) return;
  strlcat(out, key, cap);
  strlcat(out, ":", cap);
  appendEscaped(out, cap, val);
  strlcat(out, ";", cap);
}

class CameraApp : public AppBase {
public:
  AppId id() const override { return AppId::Camera; }
  const char *title() const override { return "Camera / QR"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    Ui::header(root, "Camera / QR");
    body_ = Ui::body(root);
    lv_obj_t *body = body_;
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(body, 4, 0);
    bodyPadH_ = lv_obj_get_style_pad_left(body, LV_PART_MAIN);
    qrOn_ = Settings::getInt("camera", "qr", 0) == 1;
    tab_ = Settings::getInt("camera", "tab", 0) == 1 ? 1 : 0;
    tabs_ = Ui::tabs(
        body, kTabNames, 2, tab_,
        [](void *ud, int i) {
          auto *self = static_cast<CameraApp *>(ud);
          if (i == self->tab_) return;
          self->tab_ = i;
          Settings::setInt("camera", "tab", i);
          self->showTab();
        },
        this);
    lv_obj_set_width(tabs_, lv_pct(100));
    page_ = Ui::column(body, 8);
    lv_obj_set_width(page_, lv_pct(100));
    lv_obj_set_flex_grow(page_, 1);
    lv_obj_set_style_pad_all(page_, 0, 0);
    lv_obj_set_style_pad_bottom(page_, 16, 0);
    type_ = Settings::getInt("camera", "type", 0);
    if (type_ < 0 || type_ > 3) type_ = 0;
    showTab();
    handleIntent(in);
  }

  void onIntent(const Intent &in) override { handleIntent(in); }

  void onDestroy() override {
    lv_anim_del(this, nullptr);
    leaveViewfinder(false);
  }

  void onPause() override {
    if (!viewing_) return;
    CameraLink::setQrScan(false);
    CameraLink::setViewing(false);
    viewing_ = false;
  }

  void onResume() override {
    if (tab_ != 1 || !preview_ || viewing_) return;
    CameraLink::setViewing(true);
    if (qrOn_) CameraLink::setQrScan(true);
    viewing_ = true;
    refreshState();
  }

  void onEvent(const UiEvent &ev) override {
    switch (ev.type) {
    case EventType::CamFrame:
      if (viewing_) onFrame((int)ev.i0, (int)(ev.i1 & 0xFFFF), (int)((uint32_t)ev.i1 >> 16));
      else CameraLink::frameShown((int)ev.i0);
      break;
    case EventType::CamState: refreshState(); break;
    case EventType::CamQr: onQr(static_cast<const char *>(ev.payload)); break;
    case EventType::CamSnapshot: onSnapshot(ev.i0 == 1, static_cast<const CameraLink::Snapshot *>(ev.payload)); break;
    case EventType::CamRecord: onRecord((int)ev.i0, (uint32_t)ev.i1, static_cast<const char *>(ev.payload)); break;
    default: break;
    }
  }

private:
  lv_obj_t *tabs_ = nullptr;
  lv_obj_t *page_ = nullptr;
  int tab_ = 0;
  int type_ = 0;
  lv_obj_t *form_ = nullptr;
  lv_obj_t *in1_ = nullptr;   // ssid / url / text
  lv_obj_t *in2_ = nullptr;   // wifi password
  lv_obj_t *sec_ = nullptr;   // wifi security dropdown
  lv_obj_t *frame_ = nullptr; // white quiet-zone box
  lv_obj_t *qr_ = nullptr;
  lv_obj_t *caption_ = nullptr;
  uint32_t contactId_ = 0;
  uint32_t pickIds_[ContactsStore::kMax] = {};
  struct Ctx {
    CameraApp *app;
    int idx;
  } pctx_[ContactsStore::kMax] = {};
  char payload_[kPayloadMax] = {0};
  char pendingCard_[256] = {0};
  // viewfinder
  lv_obj_t *body_ = nullptr;
  lv_coord_t bodyPadH_ = 12;
  lv_obj_t *preview_ = nullptr, *img_ = nullptr, *stateLbl_ = nullptr, *infoLbl_ = nullptr, *qrBadge_ = nullptr;
  lv_obj_t *thumb_ = nullptr, *shutter_ = nullptr, *qrBtn_ = nullptr, *recBtn_ = nullptr, *recBadge_ = nullptr;
  lv_timer_t *statsTimer_ = nullptr;
  bool viewing_ = false, haveFrame_ = false, capturing_ = false, qrOn_ = false;
  lv_img_dsc_t frameDsc_ = {};
  lv_img_dsc_t thumbDsc_ = {};
  uint16_t thumbPx_[CameraLink::kThumbW * CameraLink::kThumbH] = {};
  uint16_t thumbW_ = 0, thumbH_ = 0;
  char lastPhoto_[96] = {0};
  char qrText_[301] = {0};
  CameraLink::NodeInfo nodes_[CameraLink::kMaxNodes] = {};
  int nodeN_ = 0, nodeSel_ = -1;
  Ctx nctx_[CameraLink::kMaxNodes] = {};
  char opt_[4][48] = {};
  const char *optPtr_[4] = {};

  void handleIntent(const Intent &in) {
    if (!intentIs(in, "mecard") || !in.str[0]) return;
    strlcpy(pendingCard_, in.str, sizeof(pendingCard_));
    type_ = 3;
    if (tab_ != 0) {
      tab_ = 0;
      Ui::tabsSelect(tabs_, 0);
    }
    showTab();
  }

  void showTab() {
    lv_anim_del(this, nullptr);
    leaveViewfinder();
    lv_obj_clean(page_);
    form_ = in1_ = in2_ = sec_ = frame_ = qr_ = caption_ = nullptr;
    if (tab_ == 0) buildGenerator();
    else buildViewfinder();
  }

  // ------------------------------------------------------------ generator
  void buildGenerator() {
    lv_obj_t *t = Ui::tabs(
        page_, kTypeNames, 4, type_,
        [](void *ud, int i) {
          auto *self = static_cast<CameraApp *>(ud);
          self->type_ = i;
          Settings::setInt("camera", "type", i);
          self->pendingCard_[0] = 0;
          self->buildForm();
          self->clearCode();
        },
        this);
    lv_obj_set_width(t, lv_pct(100));
    form_ = Ui::plain(page_);
    lv_obj_set_size(form_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(form_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(form_, 6, 0);
    lv_obj_t *r = Ui::row(page_, 8);
    lv_obj_t *g = Ui::button(r, "Generate", true, [](void *ud) { static_cast<CameraApp *>(ud)->generate(); }, this);
    lv_obj_set_flex_grow(g, 1);
    Ui::button(r, LV_SYMBOL_SAVE " Save", false, [](void *ud) { static_cast<CameraApp *>(ud)->save(); }, this);

    lv_obj_t *holder = Ui::row(page_, 0);
    lv_obj_set_flex_align(holder, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    frame_ = Ui::plain(holder);
    lv_obj_set_size(frame_, kQrSize + 2 * kQuiet, kQrSize + 2 * kQuiet);
    lv_obj_set_style_bg_color(frame_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(frame_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(frame_, 8, 0);
    qr_ = lv_qrcode_create(frame_, kQrSize, lv_color_black(), lv_color_white());
    lv_obj_center(qr_);
    caption_ = Ui::labelWrap(page_, "", Theme::small());
    lv_obj_set_style_text_align(caption_, LV_TEXT_ALIGN_CENTER, 0);
    buildForm();
    if (pendingCard_[0]) {
      strlcpy(payload_, pendingCard_, sizeof(payload_));
      showCode("Contact card");
    } else {
      clearCode();
    }
  }

  void clearCode() {
    payload_[0] = 0;
    if (frame_) lv_obj_add_flag(frame_, LV_OBJ_FLAG_HIDDEN);
    if (caption_) lv_label_set_text(caption_, "Fill in the fields and tap Generate.");
  }

  void buildForm() {
    lv_obj_clean(form_);
    in1_ = in2_ = sec_ = nullptr;
    switch (type_) {
    case 0: {
      SystemStateData st = SystemState::snapshot();
      in1_ = Ui::input(form_, "Network name (SSID)", Ui::InputKind::Text, 32);
      lv_textarea_set_one_line(in1_, true);
      in2_ = Ui::input(form_, "Password", Ui::InputKind::Text, 63);
      lv_textarea_set_one_line(in2_, true);
      sec_ = Ui::dropdown(
          form_, "WPA/WPA2\nWEP\nOpen (no password)", 0,
          [](void *ud, int i) {
            auto *self = static_cast<CameraApp *>(ud);
            if (!self->in2_) return;
            if (i == 2) lv_obj_add_state(self->in2_, LV_STATE_DISABLED);
            else lv_obj_clear_state(self->in2_, LV_STATE_DISABLED);
          },
          this);
      lv_obj_set_width(sec_, lv_pct(100));
      if (st.wifiConnected && st.ssid[0]) {
        lv_textarea_set_text(in1_, st.ssid);
        // prefill the password of the matching saved network
        for (int i = 0; i < WifiStore::count(); ++i) {
          char s[33], p[65];
          if (WifiStore::get(i, s, sizeof(s), p, sizeof(p)) && !strcmp(s, st.ssid)) {
            lv_textarea_set_text(in2_, p);
            if (!p[0]) {
              lv_dropdown_set_selected(sec_, 2);
              lv_obj_add_state(in2_, LV_STATE_DISABLED);
            }
            break;
          }
        }
      }
      break;
    }
    case 1:
      in1_ = Ui::input(form_, "https://example.com", Ui::InputKind::Text, 250);
      lv_textarea_set_one_line(in1_, true);
      break;
    case 2:
      in1_ = Ui::input(form_, "Text to encode", Ui::InputKind::Multiline, 500);
      lv_obj_set_height(in1_, 90);
      break;
    default: {
      Contact c;
      bool have = contactId_ && ContactsStore::byId(contactId_, c);
      char t[64];
      snprintf(t, sizeof(t), "Contact: %s", have ? c.name : (pendingCard_[0] ? "from Contacts" : "choose..."));
      Ui::button(form_, t, false, [](void *ud) { static_cast<CameraApp *>(ud)->pickContact(); }, this);
      Ui::labelWrap(form_, "Encodes a MECARD (name, phone, email) that phone cameras can add to their contacts.", Theme::small());
      break;
    }
    }
  }

  void pickContact() {
    lv_obj_t *col = Ui::sheet("Choose contact", 400);
    int n = ContactsStore::count(), shown = 0;
    for (int i = 0; i < n && shown < ContactsStore::kMax; ++i) {
      Contact c;
      if (!ContactsStore::get(i, c)) continue;
      pickIds_[shown] = c.id;
      pctx_[shown] = Ctx{this, shown};
      Ui::RowOpts o;
      o.icon = IconId::Person;
      o.subtitle = c.phone[0] ? c.phone : c.email;
      Ui::listRow(col, c.name, o,
                  [](void *ud) {
                    auto *cx = static_cast<Ctx *>(ud);
                    CameraApp *self = cx->app;
                    self->contactId_ = self->pickIds_[cx->idx];
                    self->pendingCard_[0] = 0;
                    Ui::closeModal();
                    self->buildForm();
                    self->generate();
                  },
                  &pctx_[shown]);
      ++shown;
    }
    if (!shown) Ui::emptyState(col, IconId::Contacts, "No contacts yet.");
  }

  void generate() {
    char p[kPayloadMax] = {0};
    const char *what = "";
    switch (type_) {
    case 0: {
      const char *ssid = lv_textarea_get_text(in1_);
      const char *pass = lv_textarea_get_text(in2_);
      if (!ssid[0]) {
        Toast::show(ToastKind::Warning, "Enter the network name");
        return;
      }
      uint16_t sel = lv_dropdown_get_selected(sec_);
      strlcpy(p, "WIFI:T:", sizeof(p));
      strlcat(p, sel == 0 ? "WPA" : sel == 1 ? "WEP" : "nopass", sizeof(p));
      strlcat(p, ";S:", sizeof(p));
      appendEscaped(p, sizeof(p), ssid);
      if (sel != 2) {
        strlcat(p, ";P:", sizeof(p));
        appendEscaped(p, sizeof(p), pass);
      }
      strlcat(p, ";;", sizeof(p));
      what = "Wi-Fi network - scan to join";
      break;
    }
    case 1: {
      const char *u = lv_textarea_get_text(in1_);
      if (!u[0]) {
        Toast::show(ToastKind::Warning, "Enter a web address");
        return;
      }
      if (!strstr(u, "://")) snprintf(p, sizeof(p), "https://%s", u);
      else strlcpy(p, u, sizeof(p));
      what = "Web address";
      break;
    }
    case 2: {
      const char *t = lv_textarea_get_text(in1_);
      if (!t[0]) {
        Toast::show(ToastKind::Warning, "Enter some text");
        return;
      }
      strlcpy(p, t, sizeof(p));
      what = "Text";
      break;
    }
    default: {
      if (pendingCard_[0]) {
        strlcpy(p, pendingCard_, sizeof(p));
      } else {
        Contact c;
        if (!contactId_ || !ContactsStore::byId(contactId_, c)) {
          Toast::show(ToastKind::Warning, "Choose a contact first");
          return;
        }
        strlcpy(p, "MECARD:", sizeof(p));
        mecardField(p, sizeof(p), "N", c.name);
        mecardField(p, sizeof(p), "TEL", c.phone);
        mecardField(p, sizeof(p), "EMAIL", c.email);
        mecardField(p, sizeof(p), "NOTE", c.note);
        strlcat(p, ";", sizeof(p));
      }
      what = "Contact card";
      break;
    }
    }
    strlcpy(payload_, p, sizeof(payload_));
    showCode(what);
  }

  void showCode(const char *what) {
    if (!qr_) return;
    if (lv_qrcode_update(qr_, payload_, (uint32_t)strlen(payload_)) != LV_RES_OK) {
      Toast::show(ToastKind::Error, "Too much data for one QR code");
      clearCode();
      return;
    }
    lv_obj_clear_flag(frame_, LV_OBJ_FLAG_HIDDEN);
    char cap[96];
    snprintf(cap, sizeof(cap), "%s  \xE2\x80\xA2  %u bytes", what, (unsigned)strlen(payload_));
    lv_label_set_text(caption_, cap);
    lv_obj_update_layout(page_);
    lv_obj_scroll_to_view(frame_, LV_ANIM_ON);
  }

  void save() {
    if (!payload_[0] || !frame_) {
      Toast::show(ToastKind::Info, "Generate a code first");
      return;
    }
    lv_img_dsc_t *snap = lv_snapshot_take(frame_, LV_IMG_CF_TRUE_COLOR);
    if (!snap) {
      Toast::show(ToastKind::Error, "Not enough memory to save");
      return;
    }
    time_t now = TimeService::now();
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[24], path[96];
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
    snprintf(path, sizeof(path), "%s/qr_%s.bmp", Kit::photosDir(), stamp);
    bool ok = Kit::saveBmp(path, reinterpret_cast<const lv_color_t *>(snap->data), (int)snap->header.w, (int)snap->header.h);
    lv_snapshot_free(snap);
    if (ok) {
      char t[120];
      snprintf(t, sizeof(t), "Saved to %s", path);
      Toast::show(ToastKind::Success, t);
    } else {
      Toast::show(ToastKind::Error, "Could not save the picture");
    }
  }

  // ------------------------------------------------------------ viewfinder (camera node over ESP-NOW)
  void buildViewfinder() {
    // the preview uses the full 320 px width
    lv_obj_set_style_pad_hor(body_, 0, 0);
    lv_obj_set_style_pad_row(page_, 6, 0);
    preview_ = Ui::plain(page_);
    lv_obj_set_size(preview_, CameraLink::kFrameW, CameraLink::kFrameH);
    lv_obj_set_style_bg_color(preview_, lv_color_hex(0x050507), 0);
    lv_obj_set_style_bg_opa(preview_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(preview_, LV_OBJ_FLAG_SCROLLABLE);
    img_ = lv_img_create(preview_);
    lv_img_set_antialias(img_, false);
    lv_obj_center(img_);
    lv_obj_add_flag(img_, LV_OBJ_FLAG_HIDDEN);
    stateLbl_ = Ui::label(preview_, "", Theme::muted());
    lv_label_set_long_mode(stateLbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(stateLbl_, CameraLink::kFrameW - 40);
    lv_obj_set_style_text_align(stateLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(stateLbl_);
    // name, frame rate and signal over the top of the picture
    infoLbl_ = lv_label_create(preview_);
    lv_obj_set_style_text_font(infoLbl_, Theme::font12(), 0);
    lv_obj_set_style_text_color(infoLbl_, lv_color_white(), 0);
    lv_obj_set_style_bg_color(infoLbl_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(infoLbl_, LV_OPA_50, 0);
    lv_obj_set_style_pad_hor(infoLbl_, 6, 0);
    lv_obj_set_style_pad_ver(infoLbl_, 2, 0);
    lv_obj_set_style_radius(infoLbl_, 4, 0);
    lv_obj_align(infoLbl_, LV_ALIGN_TOP_LEFT, 6, 6);
    lv_label_set_text(infoLbl_, "");
    lv_obj_add_flag(infoLbl_, LV_OBJ_FLAG_HIDDEN);
    qrBadge_ = lv_label_create(preview_);
    lv_obj_set_style_text_font(qrBadge_, Theme::font12(), 0);
    lv_obj_set_style_text_color(qrBadge_, lv_color_white(), 0);
    lv_obj_set_style_bg_color(qrBadge_, Theme::pal().accent, 0);
    lv_obj_set_style_bg_opa(qrBadge_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(qrBadge_, 6, 0);
    lv_obj_set_style_pad_ver(qrBadge_, 2, 0);
    lv_obj_set_style_radius(qrBadge_, 4, 0);
    lv_label_set_text(qrBadge_, "Scanning for QR codes");
    lv_obj_align(qrBadge_, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_add_flag(qrBadge_, LV_OBJ_FLAG_HIDDEN);
    recBadge_ = lv_label_create(preview_);
    lv_obj_set_style_text_font(recBadge_, Theme::font12(), 0);
    lv_obj_set_style_text_color(recBadge_, lv_color_white(), 0);
    lv_obj_set_style_bg_color(recBadge_, Theme::pal().error, 0);
    lv_obj_set_style_bg_opa(recBadge_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(recBadge_, 6, 0);
    lv_obj_set_style_pad_ver(recBadge_, 2, 0);
    lv_obj_set_style_radius(recBadge_, 4, 0);
    lv_label_set_text(recBadge_, "REC 0:00");
    lv_obj_align(recBadge_, LV_ALIGN_TOP_RIGHT, -6, 6);
    lv_obj_add_flag(recBadge_, LV_OBJ_FLAG_HIDDEN);

    // controls: last photo, nodes, photo, video, QR, options
    lv_obj_t *r = Ui::row(page_, 8);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_style_pad_hor(r, 10, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    thumb_ = lv_img_create(r);
    lv_obj_set_size(thumb_, 48, 36);
    lv_img_set_size_mode(thumb_, LV_IMG_SIZE_MODE_REAL);
    lv_obj_set_style_bg_color(thumb_, Theme::pal().tile, 0);
    lv_obj_set_style_bg_opa(thumb_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(thumb_, 6, 0);
    lv_obj_set_style_clip_corner(thumb_, true, 0);
    lv_obj_add_flag(thumb_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        thumb_, [](lv_event_t *e) { static_cast<CameraApp *>(lv_event_get_user_data(e))->openLastPhoto(); },
        LV_EVENT_CLICKED, this);
    showThumb();
    Ui::iconButton(r, LV_SYMBOL_LIST, [](void *ud) { static_cast<CameraApp *>(ud)->showNodes(); }, this, 40);
    shutter_ = Ui::button(r, LV_SYMBOL_IMAGE, true, [](void *ud) { static_cast<CameraApp *>(ud)->capture(); }, this);
    lv_obj_set_flex_grow(shutter_, 1);
    recBtn_ = Ui::iconButton(r, LV_SYMBOL_VIDEO, [](void *ud) { static_cast<CameraApp *>(ud)->toggleRecord(); }, this, 40);
    showRecording();
    qrBtn_ = Ui::button(r, "QR", qrOn_, [](void *ud) { static_cast<CameraApp *>(ud)->toggleQr(); }, this);
    Ui::iconButton(r, LV_SYMBOL_SETTINGS, [](void *ud) { static_cast<CameraApp *>(ud)->showOptions(); }, this, 40);

    CameraLink::setViewing(true);
    viewing_ = true;
    if (qrOn_) CameraLink::setQrScan(true);
    if (qrOn_) lv_obj_clear_flag(qrBadge_, LV_OBJ_FLAG_HIDDEN);
    if (!statsTimer_)
      statsTimer_ = lv_timer_create([](lv_timer_t *t) { static_cast<CameraApp *>(t->user_data)->refreshState(); },
                                    1000, this);
    refreshState();
  }

  void leaveViewfinder(bool restoreLayout = true) {
    if (viewing_) {
      CameraLink::setQrScan(false);
      CameraLink::setViewing(false);
      viewing_ = false;
    }
    if (statsTimer_) lv_timer_del(statsTimer_);
    statsTimer_ = nullptr;
    preview_ = img_ = stateLbl_ = infoLbl_ = qrBadge_ = thumb_ = shutter_ = qrBtn_ = recBtn_ = recBadge_ = nullptr;
    haveFrame_ = false;
    if (restoreLayout && body_) {
      lv_obj_set_style_pad_hor(body_, bodyPadH_, 0);
      lv_obj_set_style_pad_row(page_, 8, 0);
    }
  }

  void refreshState() {
    if (!stateLbl_) return;
    CameraLink::State st = CameraLink::state();
    char name[17];
    CameraLink::activeName(name);
    char t[96] = "";
    switch (st) {
    case CameraLink::State::Idle:
    case CameraLink::State::Searching: strlcpy(t, "Searching for camera nodes...", sizeof(t)); break;
    case CameraLink::State::NoNodes: {
      CameraLink::NodeInfo n[CameraLink::kMaxNodes];
      int cnt = CameraLink::nodes(n, CameraLink::kMaxNodes);
      bool stranger = false;
      for (int i = 0; i < cnt; ++i) stranger |= !n[i].trusted && n[i].nearby;
      strlcpy(t, stranger ? "Camera node nearby. Tap " LV_SYMBOL_LIST " to pair it."
                          : "No camera node found.\nPower one on nearby.",
              sizeof(t));
      break;
    }
    case CameraLink::State::Pairing: strlcpy(t, "Pairing...", sizeof(t)); break;
    case CameraLink::State::Connecting: snprintf(t, sizeof(t), "Connecting%s%s...", name[0] ? " to " : "", name); break;
    case CameraLink::State::Connected: snprintf(t, sizeof(t), "Connected to %s", name); break;
    case CameraLink::State::Busy: snprintf(t, sizeof(t), "%s is streaming to another device", name[0] ? name : "The node"); break;
    }
    bool live = st == CameraLink::State::Connected && haveFrame_;
    lv_label_set_text(stateLbl_, t);
    showRecording();
    if (live) {
      lv_obj_add_flag(stateLbl_, LV_OBJ_FLAG_HIDDEN);
      CameraLink::Stats s = CameraLink::stats();
      char info[96];
      snprintf(info, sizeof(info), "%s  %.1f fps  %u kB/s  %u Mb/s  %d dBm", name, (double)s.fps,
               (unsigned)(s.kbps / 8), (unsigned)s.rateMbps, (int)s.rssi);
      lv_label_set_text(infoLbl_, info);
      lv_obj_clear_flag(infoLbl_, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_clear_flag(stateLbl_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(infoLbl_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(img_, LV_OBJ_FLAG_HIDDEN);
      haveFrame_ = false;
    }
  }

  void onFrame(int idx, int w, int h) {
    const uint16_t *px = CameraLink::frameBuffer(idx);
    if (!img_ || !px || w <= 0 || h <= 0 || w > CameraLink::kFrameW || h > CameraLink::kFrameH) {
      CameraLink::frameShown(idx); // not drawn: the link may reuse the other buffer
      return;
    }
    frameDsc_.header.always_zero = 0;
    frameDsc_.header.cf = LV_IMG_CF_TRUE_COLOR;
    frameDsc_.header.w = (uint32_t)w;
    frameDsc_.header.h = (uint32_t)h;
    frameDsc_.data_size = (uint32_t)w * (uint32_t)h * 2;
    frameDsc_.data = reinterpret_cast<const uint8_t *>(px);
    lv_img_cache_invalidate_src(&frameDsc_);
    lv_img_set_src(img_, &frameDsc_);
    lv_img_set_zoom(img_, w <= CameraLink::kFrameW / 2 ? 512 : 256); // 160x120 is shown doubled
    lv_obj_center(img_);
    lv_obj_invalidate(img_);
    CameraLink::frameShown(idx);
    if (!haveFrame_) {
      haveFrame_ = true;
      lv_obj_clear_flag(img_, LV_OBJ_FLAG_HIDDEN);
      refreshState();
    }
  }

  // ---- capture
  void capture() {
    if (CameraLink::state() != CameraLink::State::Connected) {
      Toast::info("Connect a camera node first");
      return;
    }
    if (capturing_) return;
    capturing_ = true;
    if (shutter_) Ui::setButtonText(shutter_, "...");
    CameraLink::snapshot();
  }

  void onSnapshot(bool ok, const CameraLink::Snapshot *s) {
    capturing_ = false;
    if (shutter_) Ui::setButtonText(shutter_, LV_SYMBOL_IMAGE);
    if (!ok || !s) {
      Toast::error("The photo could not be taken");
      return;
    }
    strlcpy(lastPhoto_, s->path, sizeof(lastPhoto_));
    if (s->w && s->h && s->w <= CameraLink::kThumbW && s->h <= CameraLink::kThumbH) {
      memcpy(thumbPx_, s->px, (size_t)s->w * s->h * 2);
      thumbW_ = s->w;
      thumbH_ = s->h;
    }
    showThumb();
    char t[128];
    snprintf(t, sizeof(t), "Photo saved to %s", s->path);
    Toast::success(t);
  }

  // ---- video
  void toggleRecord() {
    if (CameraLink::recording()) {
      CameraLink::record(false);
      return;
    }
    if (CameraLink::state() != CameraLink::State::Connected) {
      Toast::info("Connect a camera node first");
      return;
    }
    CameraLink::record(true);
  }

  void showRecording() {
    bool on = CameraLink::recording();
    if (recBtn_) {
      Ui::setButtonText(recBtn_, on ? LV_SYMBOL_STOP : LV_SYMBOL_VIDEO);
      if (on) lv_obj_set_style_bg_color(recBtn_, Theme::pal().error, 0);
      else lv_obj_remove_local_style_prop(recBtn_, LV_STYLE_BG_COLOR, 0);
    }
    if (!recBadge_) return;
    if (!on) {
      lv_obj_add_flag(recBadge_, LV_OBJ_FLAG_HIDDEN);
      return;
    }
    uint32_t s = CameraLink::recordingMs() / 1000;
    lv_label_set_text_fmt(recBadge_, "REC %lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
    lv_obj_clear_flag(recBadge_, LV_OBJ_FLAG_HIDDEN);
  }

  // state: 1 started, 0 saved, -1 failed; text: the file, or why it failed
  void onRecord(int state, uint32_t ms, const char *text) {
    showRecording();
    if (state == 1) return;
    if (state < 0) {
      Toast::error(text && text[0] ? text : "The video could not be saved");
      return;
    }
    char t[160];
    uint32_t s = ms / 1000;
    snprintf(t, sizeof(t), "Video saved (%lu:%02lu) to %s", (unsigned long)(s / 60), (unsigned long)(s % 60),
             text ? text : "the SD card");
    Toast::success(t);
  }

  void showThumb() {
    if (!thumb_ || !thumbW_) return;
    thumbDsc_.header.always_zero = 0;
    thumbDsc_.header.cf = LV_IMG_CF_TRUE_COLOR;
    thumbDsc_.header.w = thumbW_;
    thumbDsc_.header.h = thumbH_;
    thumbDsc_.data_size = (uint32_t)thumbW_ * thumbH_ * 2;
    thumbDsc_.data = reinterpret_cast<const uint8_t *>(thumbPx_);
    lv_img_cache_invalidate_src(&thumbDsc_);
    lv_img_set_src(thumb_, &thumbDsc_);
    lv_img_set_zoom(thumb_, (uint16_t)(256 * 48 / thumbW_));
  }

  void openLastPhoto() {
    if (!lastPhoto_[0]) {
      Toast::info("Photos you take appear here");
      return;
    }
    AppManager::launch(AppId::Photos, makeIntent("open_path", lastPhoto_));
  }

  // ---- QR codes from the stream
  void toggleQr() {
    qrOn_ = !qrOn_;
    Settings::setInt("camera", "qr", qrOn_ ? 1 : 0);
    CameraLink::setQrScan(qrOn_);
    if (qrBtn_) Ui::styleAsAccent(qrBtn_, qrOn_);
    if (qrBadge_) {
      if (qrOn_) lv_obj_clear_flag(qrBadge_, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(qrBadge_, LV_OBJ_FLAG_HIDDEN);
    }
    Toast::info(qrOn_ ? "Point the camera at a QR code" : "QR scanning off");
  }

  void onQr(const char *text) {
    if (!text || !text[0] || !viewing_ || Ui::modalOpen()) return;
    strlcpy(qrText_, text, sizeof(qrText_));
    char msg[200];
    switch (oslogic::qrClassify(qrText_)) {
    case oslogic::QrKind::Url:
      Ui::confirm("Open link?", qrText_, "Open",
                  [](void *ud) {
                    auto *self = static_cast<CameraApp *>(ud);
                    AppManager::launch(AppId::Browser, makeIntent("open_url", self->qrText_));
                  },
                  this);
      break;
    case oslogic::QrKind::Wifi: {
      oslogic::QrWifi w;
      if (!oslogic::qrParseWifi(qrText_, w) || !w.ssid[0]) return;
      snprintf(msg, sizeof(msg), "Network \"%s\"%s", w.ssid, w.pass[0] ? ", password included" : ", open");
      Ui::confirm("Join Wi-Fi?", msg, "Join",
                  [](void *ud) {
                    auto *self = static_cast<CameraApp *>(ud);
                    oslogic::QrWifi wf;
                    if (!oslogic::qrParseWifi(self->qrText_, wf)) return;
                    NetService::connect(wf.ssid, wf.pass);
                    wipeStr(wf.pass, sizeof(wf.pass));
                    AppManager::launch(AppId::Settings, makeIntent("page", "wifi"));
                  },
                  this);
      wipeStr(w.pass, sizeof(w.pass));
      break;
    }
    case oslogic::QrKind::Contact: {
      oslogic::QrContact c;
      if (!oslogic::qrParseContact(qrText_, c)) return;
      snprintf(msg, sizeof(msg), "%s\n%s", c.name[0] ? c.name : "(no name)", c.phone[0] ? c.phone : c.email);
      Ui::confirm("Add contact?", msg, "Add",
                  [](void *ud) {
                    auto *self = static_cast<CameraApp *>(ud);
                    oslogic::QrContact ct;
                    if (!oslogic::qrParseContact(self->qrText_, ct)) return;
                    if (ct.phone[0]) {
                      AppManager::launch(AppId::Contacts, makeIntent("add", ct.phone));
                    } else { // no number to add: keep the card as a note
                      char note[256];
                      snprintf(note, sizeof(note), "%s\n%s\n%s", ct.name[0] ? ct.name : "Contact", ct.email, ct.note);
                      AppManager::launch(AppId::Notes, makeIntent("create", note));
                    }
                  },
                  this);
      break;
    }
    default:
      Ui::confirm("Text in QR code", qrText_, "Save as note",
                  [](void *ud) {
                    auto *self = static_cast<CameraApp *>(ud);
                    AppManager::launch(AppId::Notes, makeIntent("create", self->qrText_));
                  },
                  this);
      break;
    }
  }

  // ---- nodes sheet
  void showNodes() {
    nodeN_ = CameraLink::nodes(nodes_, CameraLink::kMaxNodes);
    lv_obj_t *col = Ui::sheet("Camera nodes", 380);
    if (!nodeN_) {
      Ui::emptyState(col, IconId::Camera, "No camera nodes nearby. Power one on within a few metres.");
      return;
    }
    for (int i = 0; i < nodeN_; ++i) {
      const CameraLink::NodeInfo &n = nodes_[i];
      char sub[64];
      if (n.trusted) {
        if (n.linked && n.busy) strlcpy(sub, "Paired - streaming to another device", sizeof(sub));
        else if (n.linked) snprintf(sub, sizeof(sub), "Paired - connected, %d dBm", (int)n.rssi);
        else if (n.nearby) strlcpy(sub, "Paired - in range", sizeof(sub));
        else strlcpy(sub, "Paired - not in range", sizeof(sub));
      } else {
        snprintf(sub, sizeof(sub), "%s, %d dBm", n.pairable ? "New - can pair" : "New - press BOOT on it to pair",
                 (int)n.rssi);
      }
      Ui::RowOpts o;
      o.icon = IconId::Camera;
      o.subtitle = sub;
      o.right = n.trusted ? (n.preferred ? "In use" : "Use") : "Connect";
      nctx_[i] = Ctx{this, i};
      Ui::listRow(col, n.alias[0] ? n.alias : n.name, o,
                  [](void *ud) {
                    auto *cx = static_cast<Ctx *>(ud);
                    cx->app->nodeTapped(cx->idx);
                  },
                  &nctx_[i]);
    }
  }

  void nodeTapped(int idx) {
    if (idx < 0 || idx >= nodeN_) return;
    nodeSel_ = idx;
    const CameraLink::NodeInfo &n = nodes_[idx];
    if (!n.trusted) {
      Ui::closeModal();
      CameraLink::connect(n.mac); // pairs; the node confirms with a key exchange
      return;
    }
    static const char *const kItems[] = {"Use this node", "Forget"};
    Ui::actionSheet(n.alias[0] ? n.alias : n.name, kItems, 2,
                    [](void *ud, int pick) {
                      auto *self = static_cast<CameraApp *>(ud);
                      if (self->nodeSel_ < 0 || self->nodeSel_ >= self->nodeN_) return;
                      const CameraLink::NodeInfo &nd = self->nodes_[self->nodeSel_];
                      Ui::closeAllModals();
                      if (pick == 0) {
                        CameraLink::connect(nd.mac);
                      } else {
                        CameraLink::forget(nd.mac);
                        Toast::info("Camera node forgotten");
                      }
                    },
                    this);
  }

  // ---- options
  void showOptions() {
    static const char *const kSizes[] = {"160 x 120 (fastest)", "320 x 240", "640 x 480 (sharpest)"};
    CameraLink::Options o = CameraLink::options();
    snprintf(opt_[0], sizeof(opt_[0]), "Size: %s", kSizes[(int)o.liveSize % 3]);
    snprintf(opt_[1], sizeof(opt_[1]), "Flip upside down: %s", o.vflip ? "on" : "off");
    snprintf(opt_[2], sizeof(opt_[2]), "Mirror: %s", o.mirror ? "on" : "off");
    strlcpy(opt_[3], "All camera settings", sizeof(opt_[3]));
    for (int i = 0; i < 4; ++i) optPtr_[i] = opt_[i];
    Ui::actionSheet("Camera options", optPtr_, 4,
                    [](void *, int pick) {
                      CameraLink::Options c = CameraLink::options();
                      if (pick == 0) c.liveSize = (CameraLink::Size)(((int)c.liveSize + 1) % 3);
                      else if (pick == 1) c.vflip = !c.vflip;
                      else if (pick == 2) c.mirror = !c.mirror;
                      else if (pick == 3) {
                        AppManager::launch(AppId::Settings, makeIntent("page", "camera"));
                        return;
                      } else return;
                      CameraLink::setOptions(c);
                    },
                    this);
  }
};
} // namespace

AppBase *createCameraApp() { return new (std::nothrow) CameraApp(); }
