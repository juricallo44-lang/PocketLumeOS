#include "BtRemoteApp.h"

#include <Arduino.h>
#include <atomic>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "Theme.h"
#include "Toast.h"
#include "Widgets.h"

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if defined(SOC_BLE_SUPPORTED) && (defined(CONFIG_BLUEDROID_ENABLED) || defined(CONFIG_NIMBLE_ENABLED))
#define OS_HAS_BLE_HID 1
#include <BLEDevice.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#else
#define OS_HAS_BLE_HID 0
#endif

namespace {

// HID modifier bitmask (Report ID 1, byte 0)
constexpr uint8_t kModCtrl = 0x01;
constexpr uint8_t kModShift = 0x02;
constexpr uint8_t kModAlt = 0x04;
constexpr uint8_t kModGui = 0x08;

// USB HID Keyboard/Keypad usage codes (Usage Page 0x07)
constexpr uint8_t kKeyEnter = 0x28;
constexpr uint8_t kKeyEsc = 0x29;
constexpr uint8_t kKeyBackspace = 0x2A;
constexpr uint8_t kKeyTab = 0x2B;
constexpr uint8_t kKeySpace = 0x2C;
constexpr uint8_t kKeyF5 = 0x3E;
constexpr uint8_t kKeyPrintScr = 0x46;
constexpr uint8_t kKeyRight = 0x4F;
constexpr uint8_t kKeyLeft = 0x50;
constexpr uint8_t kKeyDown = 0x51;
constexpr uint8_t kKeyUp = 0x52;

// Consumer Control bitmask (Report ID 2, 2 bytes little-endian)
constexpr uint16_t kMediaNext = 1u << 0;
constexpr uint16_t kMediaPrev = 1u << 1;
constexpr uint16_t kMediaStop = 1u << 2;
constexpr uint16_t kMediaPlayPause = 1u << 3;
constexpr uint16_t kMediaMute = 1u << 4;
constexpr uint16_t kMediaVolUp = 1u << 5;
constexpr uint16_t kMediaVolDown = 1u << 6;
constexpr uint16_t kMediaFfwd = 1u << 7;
constexpr uint16_t kMediaRew = 1u << 8;

struct KeyStroke {
  uint8_t mod;
  uint8_t key;
};

// Map printable ASCII + newline/tab/backspace to US-QWERTY HID usage + modifier.
bool asciiToHid(char ch, KeyStroke &out) {
  if (ch >= 'a' && ch <= 'z') {
    out = {0, static_cast<uint8_t>(0x04 + (ch - 'a'))};
    return true;
  }
  if (ch >= 'A' && ch <= 'Z') {
    out = {kModShift, static_cast<uint8_t>(0x04 + (ch - 'A'))};
    return true;
  }
  if (ch >= '1' && ch <= '9') {
    out = {0, static_cast<uint8_t>(0x1E + (ch - '1'))};
    return true;
  }
  switch (ch) {
    case '0': out = {0, 0x27}; return true;
    case ' ': out = {0, kKeySpace}; return true;
    case '\n': case '\r': out = {0, kKeyEnter}; return true;
    case '\t': out = {0, kKeyTab}; return true;
    case '\b': out = {0, kKeyBackspace}; return true;
    case '!': out = {kModShift, 0x1E}; return true;
    case '@': out = {kModShift, 0x1F}; return true;
    case '#': out = {kModShift, 0x20}; return true;
    case '$': out = {kModShift, 0x21}; return true;
    case '%': out = {kModShift, 0x22}; return true;
    case '^': out = {kModShift, 0x23}; return true;
    case '&': out = {kModShift, 0x24}; return true;
    case '*': out = {kModShift, 0x25}; return true;
    case '(': out = {kModShift, 0x26}; return true;
    case ')': out = {kModShift, 0x27}; return true;
    case '-': out = {0, 0x2D}; return true;
    case '_': out = {kModShift, 0x2D}; return true;
    case '=': out = {0, 0x2E}; return true;
    case '+': out = {kModShift, 0x2E}; return true;
    case '[': out = {0, 0x2F}; return true;
    case '{': out = {kModShift, 0x2F}; return true;
    case ']': out = {0, 0x30}; return true;
    case '}': out = {kModShift, 0x30}; return true;
    case '\\': out = {0, 0x31}; return true;
    case '|': out = {kModShift, 0x31}; return true;
    case ';': out = {0, 0x33}; return true;
    case ':': out = {kModShift, 0x33}; return true;
    case '\'': out = {0, 0x34}; return true;
    case '"': out = {kModShift, 0x34}; return true;
    case '`': out = {0, 0x35}; return true;
    case '~': out = {kModShift, 0x35}; return true;
    case ',': out = {0, 0x36}; return true;
    case '<': out = {kModShift, 0x36}; return true;
    case '.': out = {0, 0x37}; return true;
    case '>': out = {kModShift, 0x37}; return true;
    case '/': out = {0, 0x38}; return true;
    case '?': out = {kModShift, 0x38}; return true;
    default: return false;
  }
}

enum class BtState : uint8_t { Off = 0, Starting, Advertising, Connected };

#if OS_HAS_BLE_HID

// Standard dual-report HID descriptor:
//   Report ID 1: 8-byte Keyboard (modifiers, reserved, 6 keys)
//   Report ID 2: 2-byte Consumer Control (9 media bits + 7 pad bits)
const uint8_t kHidReportMap[] = {
    // Keyboard (Report ID 1)
    0x05, 0x01,       // Usage Page (Generic Desktop)
    0x09, 0x06,       // Usage (Keyboard)
    0xA1, 0x01,       // Collection (Application)
    0x85, 0x01,       //   Report ID (1)
    0x05, 0x07,       //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,       //   Usage Minimum (Left Control)
    0x29, 0xE7,       //   Usage Maximum (Right GUI)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x01,       //   Logical Maximum (1)
    0x75, 0x01,       //   Report Size (1)
    0x95, 0x08,       //   Report Count (8)
    0x81, 0x02,       //   Input (Data, Var, Abs)
    0x95, 0x01,       //   Report Count (1)
    0x75, 0x08,       //   Report Size (8)
    0x81, 0x01,       //   Input (Const, Array, Abs)
    0x95, 0x06,       //   Report Count (6)
    0x75, 0x08,       //   Report Size (8)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x65,       //   Logical Maximum (101)
    0x05, 0x07,       //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,       //   Usage Minimum (0)
    0x29, 0x65,       //   Usage Maximum (101)
    0x81, 0x00,       //   Input (Data, Array, Abs)
    0xC0,             // End Collection

    // Consumer Control (Report ID 2)
    0x05, 0x0C,       // Usage Page (Consumer)
    0x09, 0x01,       // Usage (Consumer Control)
    0xA1, 0x01,       // Collection (Application)
    0x85, 0x02,       //   Report ID (2)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x01,       //   Logical Maximum (1)
    0x75, 0x01,       //   Report Size (1)
    0x95, 0x09,       //   Report Count (9)
    0x09, 0xB5,       //   Usage (Scan Next Track)
    0x09, 0xB6,       //   Usage (Scan Previous Track)
    0x09, 0xB7,       //   Usage (Stop)
    0x09, 0xCD,       //   Usage (Play/Pause)
    0x09, 0xE2,       //   Usage (Mute)
    0x09, 0xE9,       //   Usage (Volume Increment)
    0x09, 0xEA,       //   Usage (Volume Decrement)
    0x09, 0xB3,       //   Usage (Fast Forward)
    0x09, 0xB4,       //   Usage (Rewind)
    0x81, 0x02,       //   Input (Data, Var, Abs)
    0x75, 0x07,       //   Report Size (7)
    0x95, 0x01,       //   Report Count (1)
    0x81, 0x03,       //   Input (Const, Var, Abs)
    0xC0,             // End Collection
};

// Lazily initialized singleton BLE HID stack (0 RAM until user taps Start BT).
struct HidEngine {
  std::atomic<uint8_t> state{static_cast<uint8_t>(BtState::Off)};
  std::atomic<bool> wantAdv{false};
  bool initialized = false;
  BLEServer *server = nullptr;
  BLEHIDDevice *hid = nullptr;
  BLECharacteristic *inKey = nullptr;
  BLECharacteristic *inMedia = nullptr;

  class ServerCb : public BLEServerCallbacks {
  public:
    using BLEServerCallbacks::onConnect;
    using BLEServerCallbacks::onDisconnect;
    explicit ServerCb(HidEngine *e) : eng(e) {}
    void onConnect(BLEServer *) override {
      eng->state.store(static_cast<uint8_t>(BtState::Connected));
    }
    void onDisconnect(BLEServer *) override {
      if (eng->wantAdv.load()) {
        eng->state.store(static_cast<uint8_t>(BtState::Advertising));
        BLEDevice::startAdvertising();
      } else {
        eng->state.store(static_cast<uint8_t>(BtState::Off));
      }
    }
  private:
    HidEngine *eng;
  };

  class SecurityCb : public BLESecurityCallbacks {
  public:
    bool onSecurityRequest() override { return true; }
    uint32_t onPassKeyRequest() override { return 0; }
    void onPassKeyNotify(uint32_t) override {}
    bool onConfirmPIN(uint32_t) override { return true; }
#if defined(CONFIG_BLUEDROID_ENABLED)
    void onAuthenticationComplete(esp_ble_auth_cmpl_t) override {}
#elif defined(CONFIG_NIMBLE_ENABLED)
    void onAuthenticationComplete(ble_gap_conn_desc *) override {}
#endif
  };

  static void initTask(void *arg) {
    auto *self = static_cast<HidEngine *>(arg);
    if (!self->initialized) {
      BLEDevice::init("Pocketlume Remote");

      auto *sec = new (std::nothrow) BLESecurity();
      if (sec) {
        sec->setCapability(ESP_IO_CAP_NONE);
        sec->setAuthenticationMode(true, false, true);
      }
      auto *secCb = new (std::nothrow) SecurityCb();
      if (secCb) BLEDevice::setSecurityCallbacks(secCb);

      self->server = BLEDevice::createServer();
      auto *srvCb = new (std::nothrow) ServerCb(self);
      if (self->server && srvCb) self->server->setCallbacks(srvCb);

      self->hid = new (std::nothrow) BLEHIDDevice(self->server);
      if (self->hid) {
        self->hid->manufacturer()->setValue("Pocketlume");
        self->hid->pnp(0x02, 0xE502, 0xA111, 0x0210);
        self->hid->hidInfo(0x00, 0x01);
        self->hid->reportMap(const_cast<uint8_t *>(kHidReportMap), sizeof(kHidReportMap));
        self->inKey = self->hid->inputReport(1);
        self->inMedia = self->hid->inputReport(2);
        self->hid->setBatteryLevel(100);
        self->hid->startServices();

        BLEAdvertising *adv = BLEDevice::getAdvertising();
        if (adv) {
          adv->setAppearance(HID_KEYBOARD);
          adv->addServiceUUID(self->hid->hidService()->getUUID());
          adv->setScanResponse(true);
          adv->setMinPreferred(0x06);
          adv->setMaxPreferred(0x12);
        }
        self->initialized = true;
      }
    }

    if (self->initialized && self->wantAdv.load()) {
      BLEDevice::startAdvertising();
      self->state.store(static_cast<uint8_t>(BtState::Advertising));
    } else {
      self->state.store(static_cast<uint8_t>(BtState::Off));
    }
    vTaskDelete(nullptr);
  }

  void start() {
    BtState st = getState();
    if (st == BtState::Starting || st == BtState::Advertising || st == BtState::Connected) return;
    wantAdv.store(true);
    if (initialized) {
      BLEDevice::startAdvertising();
      state.store(static_cast<uint8_t>(BtState::Advertising));
      return;
    }
    state.store(static_cast<uint8_t>(BtState::Starting));
    // Internal RAM stack required: BLE init touches NVS for bonding keys.
    xTaskCreatePinnedToCore(initTask, "ble_hid_init", 4096, this, 1, nullptr, 0);
  }

  void stop() {
    wantAdv.store(false);
    if (!initialized) {
      state.store(static_cast<uint8_t>(BtState::Off));
      return;
    }
    BLEDevice::stopAdvertising();
    if (getState() != BtState::Connected) {
      state.store(static_cast<uint8_t>(BtState::Off));
    }
  }

  BtState getState() const { return static_cast<BtState>(state.load()); }

  bool sendKeyReport(uint8_t mod, uint8_t key) {
    if (getState() != BtState::Connected || !inKey) return false;
    uint8_t rep[8] = {mod, 0, key, 0, 0, 0, 0, 0};
    inKey->setValue(rep, sizeof(rep));
    inKey->notify();
    return true;
  }

  bool sendMediaReport(uint16_t bits) {
    if (getState() != BtState::Connected || !inMedia) return false;
    uint8_t rep[2] = {static_cast<uint8_t>(bits & 0xFFu), static_cast<uint8_t>((bits >> 8) & 0xFFu)};
    inMedia->setValue(rep, sizeof(rep));
    inMedia->notify();
    return true;
  }
};

HidEngine &engine() {
  static HidEngine s;
  return s;
}

#else

struct HidEngine {
  void start() {}
  void stop() {}
  BtState getState() const { return BtState::Off; }
  bool sendKeyReport(uint8_t, uint8_t) { return false; }
  bool sendMediaReport(uint16_t) { return false; }
};

HidEngine &engine() {
  static HidEngine s;
  return s;
}

#endif

enum class QueuedKind : uint8_t { Key, Media };
struct QueuedAction {
  QueuedKind kind;
  uint8_t mod;
  uint8_t key;
  uint16_t media;
};

constexpr int kQueueCap = 128;

} // namespace

struct BtRemoteApp::Impl {
  lv_obj_t *root = nullptr;
  lv_obj_t *toggleBtn = nullptr;
  lv_obj_t *statusDot = nullptr;
  lv_obj_t *statusLbl = nullptr;
  lv_obj_t *hintLbl = nullptr;
  lv_obj_t *tabsObj = nullptr;
  lv_obj_t *page = nullptr;
  lv_obj_t *textInput = nullptr;
  lv_timer_t *pollTimer = nullptr;

  int activeTab = 0; // 0 Media, 1 Slides, 2 Keys
  BtState lastState = BtState::Off;
  uint32_t feedbackUntil = 0;
  char feedbackText[40] = {};

  // Non-blocking HID press/release queue driven by pollTimer (25 ms tick)
  QueuedAction queue[kQueueCap] = {};
  int qHead = 0;
  int qTail = 0;
  bool keyDown = false;
  QueuedKind downKind = QueuedKind::Key;

  bool enqueue(const QueuedAction &a) {
    int next = (qTail + 1) % kQueueCap;
    if (next == qHead) return false;
    queue[qTail] = a;
    qTail = next;
    return true;
  }

  void showFeedback(const char *msg) {
    snprintf(feedbackText, sizeof(feedbackText), "%s", msg);
    feedbackUntil = millis() + 1400;
    refreshStatus(true);
  }

  void sendKey(uint8_t mod, uint8_t key, const char *label) {
    AudioService::keyClick();
    if (engine().getState() != BtState::Connected) {
      Toast::warning("Pair with a device first");
      return;
    }
    enqueue({QueuedKind::Key, mod, key, 0});
    if (label) {
      char buf[40];
      snprintf(buf, sizeof(buf), "Sent: %s", label);
      showFeedback(buf);
    }
  }

  void sendMedia(uint16_t bits, const char *label) {
    AudioService::keyClick();
    if (engine().getState() != BtState::Connected) {
      Toast::warning("Pair with a device first");
      return;
    }
    enqueue({QueuedKind::Media, 0, 0, bits});
    if (label) {
      char buf[40];
      snprintf(buf, sizeof(buf), "Sent: %s", label);
      showFeedback(buf);
    }
  }

  void sendText(bool withEnter) {
    AudioService::keyClick();
    if (!textInput) return;
    if (engine().getState() != BtState::Connected) {
      Toast::warning("Pair with a device first");
      return;
    }
    const char *txt = lv_textarea_get_text(textInput);
    if (!txt || !txt[0]) {
      if (withEnter) sendKey(0, kKeyEnter, "Enter");
      return;
    }
    int count = 0;
    for (const char *p = txt; *p; ++p) {
      KeyStroke ks{};
      if (asciiToHid(*p, ks)) {
        if (!enqueue({QueuedKind::Key, ks.mod, ks.key, 0})) break;
        ++count;
      }
    }
    if (withEnter) enqueue({QueuedKind::Key, 0, kKeyEnter, 0});
    lv_textarea_set_text(textInput, "");
    char buf[40];
    snprintf(buf, sizeof(buf), "Typing %d chars...", count);
    showFeedback(buf);
  }

  void tick() {
    // 1. Step non-blocking HID report press -> release
    if (keyDown) {
      if (downKind == QueuedKind::Key) {
        engine().sendKeyReport(0, 0);
      } else {
        engine().sendMediaReport(0);
      }
      keyDown = false;
    } else if (qHead != qTail) {
      QueuedAction a = queue[qHead];
      qHead = (qHead + 1) % kQueueCap;
      if (engine().getState() == BtState::Connected) {
        bool ok = (a.kind == QueuedKind::Key)
                      ? engine().sendKeyReport(a.mod, a.key)
                      : engine().sendMediaReport(a.media);
        if (ok) {
          keyDown = true;
          downKind = a.kind;
        }
      } else {
        qHead = qTail; // drop pending when disconnected
      }
    }

    // 2. Refresh connection status banner
    BtState st = engine().getState();
    bool fbExpired = (feedbackUntil != 0 && static_cast<int32_t>(millis() - feedbackUntil) >= 0);
    if (fbExpired) feedbackUntil = 0;
    if (st != lastState || fbExpired) {
      refreshStatus(false);
    }
  }

  void refreshStatus(bool force) {
    BtState st = engine().getState();
    if (!force && st == lastState && feedbackUntil == 0) return;
    lastState = st;

    const auto &p = Theme::pal();
    lv_color_t dotCol = p.muted;
    const char *stText = "Bluetooth Off";
    const char *subText = "Tap Start to pair as \"Pocketlume Remote\"";

    switch (st) {
      case BtState::Off:
        dotCol = p.muted;
        stText = "Bluetooth Off";
        subText = "Tap Start to advertise HID remote";
        break;
      case BtState::Starting:
        dotCol = p.warning;
        stText = "Starting Bluetooth...";
        subText = "Initializing BLE HID stack";
        break;
      case BtState::Advertising:
        dotCol = p.accent;
        stText = "Ready to Pair";
        subText = "Connect \"Pocketlume Remote\" on PC/Phone";
        break;
      case BtState::Connected:
        dotCol = p.success;
        stText = "Connected";
        subText = (feedbackUntil != 0 && feedbackText[0]) ? feedbackText : "Paired · taps send live HID commands";
        break;
    }

    if (statusDot) lv_obj_set_style_bg_color(statusDot, dotCol, 0);
    if (statusLbl) lv_label_set_text(statusLbl, stText);
    if (hintLbl) lv_label_set_text(hintLbl, subText);

    if (toggleBtn) {
      bool active = (st == BtState::Starting || st == BtState::Advertising || st == BtState::Connected);
      Ui::setButtonText(toggleBtn, active ? "Stop" : "Start");
      Ui::styleAsAccent(toggleBtn, !active);
    }
  }

  // Helper to build a tactile button inside a flex row with equal width.
  lv_obj_t *padBtn(lv_obj_t *parent, const char *text, lv_coord_t h, bool accent,
                   lv_event_cb_t cb, void *cbUd) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, h);
    lv_obj_add_style(b, accent ? Theme::accent() : Theme::btn(), 0);
    lv_obj_add_style(b, accent ? Theme::accentPressed() : Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_pad_all(b, 4, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, cbUd);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, accent ? Theme::pal().ink : Theme::pal().text, 0);
    lv_obj_set_style_text_font(l, Theme::font14(), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    return b;
  }

  void buildMediaTab() {
    // Hero Play/Pause button
    lv_obj_t *r0 = Ui::row(page, 8);
    lv_obj_set_width(r0, lv_pct(100));
    padBtn(r0, LV_SYMBOL_PLAY "  Play / Pause  " LV_SYMBOL_PAUSE, 56, true,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaPlayPause, "Play / Pause");
           },
           this);

    // Transport row: Prev / Stop / Next
    lv_obj_t *r1 = Ui::row(page, 8);
    lv_obj_set_width(r1, lv_pct(100));
    padBtn(r1, LV_SYMBOL_PREV "\nPrev", 54, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaPrev, "Previous");
           },
           this);
    padBtn(r1, LV_SYMBOL_STOP "\nStop", 54, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaStop, "Stop");
           },
           this);
    padBtn(r1, LV_SYMBOL_NEXT "\nNext", 54, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaNext, "Next");
           },
           this);

    // Volume row: Vol- / Mute / Vol+
    lv_obj_t *r2 = Ui::row(page, 8);
    lv_obj_set_width(r2, lv_pct(100));
    padBtn(r2, LV_SYMBOL_VOLUME_MID " -", 52, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaVolDown, "Vol -");
           },
           this);
    padBtn(r2, LV_SYMBOL_MUTE "\nMute", 52, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaMute, "Mute");
           },
           this);
    padBtn(r2, LV_SYMBOL_VOLUME_MAX " +", 52, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendMedia(kMediaVolUp, "Vol +");
           },
           this);

    // Video shortcuts row (YouTube / VLC / Netflix)
    Ui::sectionTitle(page, "VIDEO SHORTCUTS");
    lv_obj_t *r3 = Ui::row(page, 8);
    lv_obj_set_width(r3, lv_pct(100));
    padBtn(r3, "-10s (J)", 44, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, 0x0D, "Rewind (J)");
           },
           this);
    padBtn(r3, "Full (F)", 44, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, 0x09, "Fullscreen (F)");
           },
           this);
    padBtn(r3, "+10s (L)", 44, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, 0x0F, "Forward (L)");
           },
           this);
  }

  void buildSlidesTab() {
    // Big Prev / Next Slide clicker buttons
    lv_obj_t *r0 = Ui::row(page, 10);
    lv_obj_set_width(r0, lv_pct(100));
    padBtn(r0, LV_SYMBOL_LEFT "\nPREV\nSLIDE", 112, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyLeft, "Prev Slide");
           },
           this);
    padBtn(r0, LV_SYMBOL_RIGHT "\nNEXT\nSLIDE", 112, true,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyRight, "Next Slide");
           },
           this);

    // Vertical nav + Enter/Esc
    lv_obj_t *r1 = Ui::row(page, 8);
    lv_obj_set_width(r1, lv_pct(100));
    padBtn(r1, LV_SYMBOL_UP " Up", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyUp, "Up");
           },
           this);
    padBtn(r1, LV_SYMBOL_DOWN " Down", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyDown, "Down");
           },
           this);
    padBtn(r1, "Enter", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyEnter, "Enter");
           },
           this);

    // Presentation tools
    Ui::sectionTitle(page, "PRESENTATION");
    lv_obj_t *r2 = Ui::row(page, 8);
    lv_obj_set_width(r2, lv_pct(100));
    padBtn(r2, "Start\n(F5)", 48, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyF5, "Start Slides (F5)");
           },
           this);
    padBtn(r2, "Black\n(B)", 48, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, 0x05, "Black Screen (B)");
           },
           this);
    padBtn(r2, "Exit\n(Esc)", 48, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyEsc, "Escape");
           },
           this);
  }

  void buildKeysTab() {
    // Type & Send text box
    lv_obj_t *typeCard = Ui::card(page);
    lv_obj_set_style_pad_all(typeCard, 10, 0);
    lv_obj_set_style_pad_row(typeCard, 8, 0);

    textInput = Ui::input(typeCard, "Type text to send to PC...", Ui::InputKind::Text, 80);
    lv_obj_set_width(textInput, lv_pct(100));
    Ui::onInputDone(textInput, [](void *ud) { static_cast<Impl *>(ud)->sendText(true); }, this);

    lv_obj_t *sendRow = Ui::row(typeCard, 8);
    lv_obj_set_width(sendRow, lv_pct(100));
    padBtn(sendRow, "Send Text", 36, true,
           [](lv_event_t *e) { static_cast<Impl *>(lv_event_get_user_data(e))->sendText(false); },
           this);
    padBtn(sendRow, "Send + Enter", 36, false,
           [](lv_event_t *e) { static_cast<Impl *>(lv_event_get_user_data(e))->sendText(true); },
           this);

    Ui::sectionTitle(page, "PC SHORTCUTS");
    lv_obj_t *r1 = Ui::row(page, 8);
    lv_obj_set_width(r1, lv_pct(100));
    padBtn(r1, "Copy\nCtrl+C", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(kModCtrl, 0x06, "Ctrl+C");
           },
           this);
    padBtn(r1, "Paste\nCtrl+V", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(kModCtrl, 0x19, "Ctrl+V");
           },
           this);
    padBtn(r1, "Undo\nCtrl+Z", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(kModCtrl, 0x1D, "Ctrl+Z");
           },
           this);

    lv_obj_t *r2 = Ui::row(page, 8);
    lv_obj_set_width(r2, lv_pct(100));
    padBtn(r2, "Switch\nAlt+Tab", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(kModAlt, kKeyTab, "Alt+Tab");
           },
           this);
    padBtn(r2, "Lock\nWin+L", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(kModGui, 0x0F, "Lock PC");
           },
           this);
    padBtn(r2, "Shot\nPrtSc", 46, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyPrintScr, "PrintScreen");
           },
           this);

    lv_obj_t *r3 = Ui::row(page, 8);
    lv_obj_set_width(r3, lv_pct(100));
    padBtn(r3, "Space", 38, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeySpace, "Space");
           },
           this);
    padBtn(r3, "Bksp", 38, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyBackspace, "Backspace");
           },
           this);
    padBtn(r3, "Enter", 38, false,
           [](lv_event_t *e) {
             static_cast<Impl *>(lv_event_get_user_data(e))->sendKey(0, kKeyEnter, "Enter");
           },
           this);
  }

  void rebuildTab() {
    if (!page) return;
    textInput = nullptr;
    lv_obj_clean(page);
    if (activeTab == 0) {
      buildMediaTab();
    } else if (activeTab == 1) {
      buildSlidesTab();
    } else {
      buildKeysTab();
    }
  }
};

void BtRemoteApp::onCreate(lv_obj_t *root, const Intent &) {
  d = new (std::nothrow) Impl();
  if (!d) return;
  d->root = root;

  Ui::header(root, "BT Remote");

  lv_obj_t *body = Ui::body(root);
  lv_obj_set_style_pad_row(body, 8, 0);

  // Connection status banner + Start/Stop toggle button
  lv_obj_t *stCard = Ui::card(body);
  lv_obj_set_style_pad_all(stCard, 10, 0);
  lv_obj_set_flex_flow(stCard, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(stCard, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(stCard, 8, 0);

  d->statusDot = lv_obj_create(stCard);
  lv_obj_set_size(d->statusDot, 12, 12);
  lv_obj_set_style_radius(d->statusDot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(d->statusDot, 0, 0);
  lv_obj_set_style_bg_opa(d->statusDot, LV_OPA_COVER, 0);
  lv_obj_clear_flag(d->statusDot, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *stCol = Ui::plain(stCard);
  lv_obj_set_flex_grow(stCol, 1);
  lv_obj_set_height(stCol, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(stCol, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(stCol, 2, 0);

  d->statusLbl = Ui::label(stCol, "Bluetooth Off", Theme::text());
  lv_label_set_long_mode(d->statusLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(d->statusLbl, lv_pct(100));

  d->hintLbl = Ui::label(stCol, "Tap Start to advertise HID remote", Theme::muted());
  lv_label_set_long_mode(d->hintLbl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(d->hintLbl, lv_pct(100));

  d->toggleBtn = Ui::button(
      stCard, "Start", true,
      [](void *ud) {
        auto *self = static_cast<Impl *>(ud);
        AudioService::keyClick();
#if !OS_HAS_BLE_HID
        Toast::warning("BLE not supported on this target");
        (void)self;
#else
        BtState st = engine().getState();
        if (st == BtState::Off) {
          engine().start();
          Toast::info("Advertising \"Pocketlume Remote\"");
        } else {
          engine().stop();
          Toast::info("Advertising stopped");
        }
        self->refreshStatus(true);
#endif
      },
      d);
  lv_obj_set_size(d->toggleBtn, 68, 34);

  // Mode tabs: Media / Slides / Keys
  static const char *const kTabs[] = {"Media", "Slides", "Keys"};
  d->tabsObj = Ui::tabs(
      body, kTabs, 3, 0,
      [](void *ud, int idx) {
        auto *self = static_cast<Impl *>(ud);
        self->activeTab = idx;
        self->rebuildTab();
      },
      d);

  // Tab content container
  d->page = Ui::plain(body);
  lv_obj_set_width(d->page, lv_pct(100));
  lv_obj_set_height(d->page, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(d->page, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(d->page, 8, 0);

  d->rebuildTab();
  d->refreshStatus(true);

  d->pollTimer = lv_timer_create(
      [](lv_timer_t *t) { static_cast<Impl *>(t->user_data)->tick(); }, 25, d);
}

void BtRemoteApp::onDestroy() {
  if (!d) return;
  if (d->pollTimer) {
    lv_timer_del(d->pollTimer);
    d->pollTimer = nullptr;
  }
  // Ensure no key stays stuck down if the user exits mid-tap
  if (d->keyDown) {
    if (d->downKind == QueuedKind::Key) {
      engine().sendKeyReport(0, 0);
    } else {
      engine().sendMediaReport(0);
    }
  }
  delete d;
  d = nullptr;
}

AppBase *createBtRemoteApp() { return new (std::nothrow) BtRemoteApp(); }
