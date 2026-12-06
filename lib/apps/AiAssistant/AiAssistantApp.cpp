#include "AiAssistantApp.h"

#include <ctype.h>
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "AppKit.h"
#include "AppManager.h"
#include "Keyboard.h"
#include "NetService.h"
#include "Settings.h"
#include "Storage.h"
#include "SystemState.h"
#include "Theme.h"
#include "Toast.h"
#include "os_logic/aichat.h"

namespace {
using oslogic::aichat::Attachment;
using oslogic::aichat::Provider;
using oslogic::aichat::Turn;

constexpr const char *kNs = "ai";
constexpr int kMaxMsgs = 16;
constexpr int kContextMsgs = 10;
constexpr int kMaxModels = 256;
constexpr int kMaxModelRows = 60;
constexpr int kMaxPickEntries = 128;
constexpr size_t kMsgCap = 1536;
constexpr size_t kReqBufCap = 12 * 1024;
constexpr size_t kRespBufCap = 32 * 1024;
constexpr size_t kModelsRespCap = 192 * 1024;
constexpr size_t kMaxImageAttachBytes = 180 * 1024;
constexpr size_t kMaxTextAttachBytes = 12 * 1024;
constexpr uint32_t kTimeoutMs = 35000;

struct Msg {
  bool user;
  bool error;
  char text[kMsgCap];
};

void trimWhitespace(char *s) {
  if (!s) return;
  size_t start = 0;
  while (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n') ++start;
  if (start) memmove(s, s + start, strlen(s + start) + 1);
  size_t len = strlen(s);
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
    s[--len] = '\0';
}

void maskKey(const char *key, char *out, size_t cap) {
  size_t n = key ? strlen(key) : 0;
  if (n == 0) {
    strlcpy(out, "Not set", cap);
  } else if (n <= 8) {
    strlcpy(out, "Set (****)", cap);
  } else {
    snprintf(out, cap, "%.4s...%s", key, key + n - 3);
  }
}

bool containsNoCase(const char *hay, const char *needle) {
  if (!needle || !needle[0]) return true;
  if (!hay) return false;
  size_t nl = strlen(needle);
  for (const char *p = hay; *p; ++p) {
    size_t i = 0;
    while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) ++i;
    if (i == nl) return true;
  }
  return false;
}

int cmpModelId(const void *a, const void *b) {
  return strcasecmp(static_cast<const char *>(a), static_cast<const char *>(b));
}

bool isImageFile(const char *name) {
  return Storage::hasExt(name, "jpg") || Storage::hasExt(name, "jpeg") || Storage::hasExt(name, "png");
}

const char *imageMimeType(const char *name) {
  if (Storage::hasExt(name, "png")) return "image/png";
  return "image/jpeg";
}

bool isAttachableText(const char *name) {
  static const char *const kExts[] = {"txt", "md", "json", "csv", "log", "ini", "jsonl",
                                      "py",  "c",  "cpp",  "h",   "js",  "html", "xml", "yaml", "yml"};
  for (const char *e : kExts)
    if (Storage::hasExt(name, e)) return true;
  return false;
}

void fmtSize(uint32_t b, char *out, size_t cap) {
  if (b < 1024) snprintf(out, cap, "%u B", (unsigned)b);
  else if (b < 1024u * 1024u) snprintf(out, cap, "%.1f KB", b / 1024.0);
  else snprintf(out, cap, "%.1f MB", b / (1024.0 * 1024.0));
}

class AiAssistantApp : public AppBase {
public:
  ~AiAssistantApp() override {
    if (msgs_) heap_caps_free(msgs_);
    if (models_) heap_caps_free(models_);
    if (pickEntries_) heap_caps_free(pickEntries_);
  }

  AppId id() const override { return AppId::AiAssistant; }
  const char *title() const override { return "AI Assistant"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    msgs_ = static_cast<Msg *>(heap_caps_calloc(kMaxMsgs, sizeof(Msg), MALLOC_CAP_SPIRAM));
    models_ = static_cast<char (*)[80]>(heap_caps_calloc(kMaxModels, 80, MALLOC_CAP_SPIRAM));
    loadConfig();

    hdr_ = Ui::header(root, "AI Assistant", LV_SYMBOL_SETTINGS,
                      [](void *ud) { static_cast<AiAssistantApp *>(ud)->openSettings(); }, this);

    page_ = Ui::plain(root);
    lv_obj_add_style(page_, Theme::screen(), 0);
    lv_obj_set_pos(page_, 0, Ui::kHeaderH);
    lv_obj_set_size(page_, lv_obj_get_width(root), lv_obj_get_height(root) - Ui::kHeaderH);
    lv_obj_set_flex_flow(page_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_bottom(page_, 6, 0);
    lv_obj_set_style_pad_row(page_, 4, 0);

    status_ = Ui::label(page_, "", Theme::small());
    lv_obj_set_width(status_, lv_pct(100));
    lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);

    list_ = Ui::column(page_, 8);
    lv_obj_set_width(list_, lv_pct(100));
    lv_obj_set_flex_grow(list_, 1);

    // Attachment preview chip (hidden until a photo or file is attached)
    attachBar_ = Ui::row(page_, 6);
    lv_obj_set_width(attachBar_, lv_pct(100));
    lv_obj_set_style_pad_hor(attachBar_, 10, 0);
    lv_obj_set_style_pad_ver(attachBar_, 4, 0);
    lv_obj_add_style(attachBar_, Theme::tile(), 0);
    lv_obj_set_flex_align(attachBar_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    attachLbl_ = Ui::label(attachBar_, "", Theme::small());
    lv_label_set_long_mode(attachLbl_, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(attachLbl_, 1);
    lv_obj_set_width(attachLbl_, 10);
    Ui::iconButton(
        attachBar_, LV_SYMBOL_CLOSE, [](void *ud) { static_cast<AiAssistantApp *>(ud)->clearAttachment(); }, this, 28);
    lv_obj_add_flag(attachBar_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *bar = Ui::row(page_, 6);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    Ui::iconButton(
        bar, LV_SYMBOL_PLUS, [](void *ud) { static_cast<AiAssistantApp *>(ud)->openAttachPicker(nullptr); }, this, 40);

    input_ = Ui::input(bar, "Ask anything...", Ui::InputKind::Text, 400);
    lv_textarea_set_one_line(input_, true);
    lv_obj_set_flex_grow(input_, 1);
    lv_obj_set_width(input_, 10);
    Ui::onInputDone(input_, [](void *ud) { static_cast<AiAssistantApp *>(ud)->onSendOrCancel(); }, this);
    KIT_EVENT(input_, AiAssistantApp, onInputFocus, LV_EVENT_FOCUSED);
    KIT_EVENT(input_, AiAssistantApp, onInputFocus, LV_EVENT_DEFOCUSED);

    sendBtn_ = Ui::iconButton(
        bar, LV_SYMBOL_RIGHT, [](void *ud) { static_cast<AiAssistantApp *>(ud)->onSendOrCancel(); }, this, 44);

    rebuildChat();
    updateStatus();
  }

  void onResume() override { updateStatus(); }

  void onDestroy() override {
    lv_async_call_cancel(asyncOpenSettings, this);
    lv_async_call_cancel(asyncOpenAttach, this);
    lv_async_call_cancel(asyncFilterModels, this);
    if (reqId_) {
      NetService::cancel(reqId_);
      reqId_ = 0;
    }
    if (modelsReqId_) {
      NetService::cancel(modelsReqId_);
      modelsReqId_ = 0;
    }
    modelList_ = nullptr;
    modelFilter_ = nullptr;
    modelStatus_ = nullptr;
    Keyboard::hide();
  }

  void onEvent(const UiEvent &ev) override {
    if (ev.type == EventType::NetStatus) {
      updateStatus();
      return;
    }
    if (ev.type != EventType::NetResult) return;

    if (modelsReqId_ && ev.requestId == modelsReqId_) {
      onModelsResult(ev);
      return;
    }

    if (!reqId_ || ev.requestId != reqId_) return;
    reqId_ = 0;
    setSendBusy(false);

    if (ev.i0 < 0) {
      if (ev.i0 != NetService::kErrCancelled) appendMsg(false, true, NetService::errorText(ev.i0));
      updateStatus();
      return;
    }

    const char *body = static_cast<const char *>(ev.payload);
    size_t len = ev.len;
    char *reply = static_cast<char *>(heap_caps_malloc(kMsgCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    char *clean = static_cast<char *>(heap_caps_malloc(kMsgCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    char errMsg[192] = {0};

    if (!reply || !clean) {
      appendMsg(false, true, "Out of memory");
    } else if (body && oslogic::aichat::extractReply(provider_, body, len, reply, kMsgCap, errMsg, sizeof(errMsg))) {
      oslogic::aichat::sanitizeForDisplay(reply, clean, kMsgCap);
      appendMsg(false, false, clean[0] ? clean : "(Empty response)");
    } else {
      char msg[240];
      if (errMsg[0]) {
        oslogic::aichat::sanitizeForDisplay(errMsg, clean, kMsgCap);
        snprintf(msg, sizeof(msg), "API error (%ld): %.180s", (long)ev.i0, clean);
      } else if (ev.i0 == 401 || ev.i0 == 403) {
        snprintf(msg, sizeof(msg), "Invalid API key (HTTP %ld). Check AI Settings.", (long)ev.i0);
      } else if (ev.i0 == 429) {
        snprintf(msg, sizeof(msg), "Rate limit or quota reached (HTTP 429).");
      } else {
        snprintf(msg, sizeof(msg), "Cloud error (HTTP %ld).", (long)ev.i0);
      }
      appendMsg(false, true, msg);
    }

    if (reply) heap_caps_free(reply);
    if (clean) heap_caps_free(clean);
    updateStatus();
  }

private:
  struct IdxCtx {
    AiAssistantApp *self;
    int idx;
  };

  lv_obj_t *root_ = nullptr;
  Ui::Header hdr_{};
  lv_obj_t *page_ = nullptr;
  lv_obj_t *status_ = nullptr;
  lv_obj_t *list_ = nullptr;
  lv_obj_t *attachBar_ = nullptr;
  lv_obj_t *attachLbl_ = nullptr;
  lv_obj_t *input_ = nullptr;
  lv_obj_t *sendBtn_ = nullptr;

  Msg *msgs_ = nullptr;
  int msgCount_ = 0;
  uint32_t reqId_ = 0;

  Provider provider_ = Provider::Google;
  char googleKey_[164] = {0};
  char nvidiaKey_[164] = {0};
  char googleModel_[80] = {0};
  char nvidiaModel_[80] = {0};

  // Live model picker state
  char (*models_)[80] = nullptr;
  int modelCount_ = 0;
  Provider modelsProvider_ = Provider::Google;
  uint32_t modelsReqId_ = 0;
  lv_obj_t *modelList_ = nullptr;
  lv_obj_t *modelFilter_ = nullptr;
  lv_obj_t *modelStatus_ = nullptr;
  IdxCtx modelCtx_[kMaxModelRows] = {};

  // Attachment state
  char attachPath_[256] = {0};
  char attachName_[64] = {0};
  bool attachIsImage_ = false;
  uint32_t attachSize_ = 0;
  DirEntry *pickEntries_ = nullptr;
  int pickCount_ = 0;
  char pickDir_[192] = {0};
  int pickTab_ = 0; // 0 = Photos, 1 = SD card, 2 = Internal
  IdxCtx pickCtx_[kMaxPickEntries] = {};

  const char *activeKey() const { return provider_ == Provider::Google ? googleKey_ : nvidiaKey_; }
  const char *activeModel() const { return provider_ == Provider::Google ? googleModel_ : nvidiaModel_; }
  const char *providerName() const { return provider_ == Provider::Google ? "Google" : "NVIDIA"; }

  static void asyncOpenSettings(void *ud) { static_cast<AiAssistantApp *>(ud)->openSettings(); }
  static void asyncOpenAttach(void *ud) {
    auto *self = static_cast<AiAssistantApp *>(ud);
    self->openAttachPicker(self->pickDir_);
  }
  static void asyncFilterModels(void *ud) { static_cast<AiAssistantApp *>(ud)->populateModelList(); }

  void loadConfig() {
    int p = Settings::getInt(kNs, "prov", 0);
    provider_ = (p == 1) ? Provider::Nvidia : Provider::Google;
    Settings::getStr(kNs, "gkey", googleKey_, sizeof(googleKey_), "");
    Settings::getStr(kNs, "nkey", nvidiaKey_, sizeof(nvidiaKey_), "");
    Settings::getStr(kNs, "gmod", googleModel_, sizeof(googleModel_), oslogic::aichat::kDefaultGoogleModel);
    Settings::getStr(kNs, "nmod", nvidiaModel_, sizeof(nvidiaModel_), oslogic::aichat::kDefaultNvidiaModel);
    if (!googleModel_[0]) strlcpy(googleModel_, oslogic::aichat::kDefaultGoogleModel, sizeof(googleModel_));
    if (!nvidiaModel_[0]) strlcpy(nvidiaModel_, oslogic::aichat::kDefaultNvidiaModel, sizeof(nvidiaModel_));
  }

  void saveConfig() {
    Settings::setInt(kNs, "prov", (int)provider_);
    Settings::setStr(kNs, "gkey", googleKey_);
    Settings::setStr(kNs, "nkey", nvidiaKey_);
    Settings::setStr(kNs, "gmod", googleModel_);
    Settings::setStr(kNs, "nmod", nvidiaModel_);
  }

  void updateStatus() {
    if (!status_) return;
    char s[128];
    if (reqId_) {
      snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  Thinking...", providerName());
    } else if (!activeKey()[0]) {
      snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  No API key - tap gear to set", providerName());
    } else if (!SystemState::snapshot().wifiConnected) {
      snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  Wi-Fi offline", providerName());
    } else {
      snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  %s", providerName(), activeModel());
    }
    lv_label_set_text(status_, s);
  }

  void setSendBusy(bool busy) {
    if (!sendBtn_) return;
    Ui::setButtonText(sendBtn_, busy ? LV_SYMBOL_CLOSE : LV_SYMBOL_RIGHT);
  }

  void clearAttachment() {
    attachPath_[0] = '\0';
    attachName_[0] = '\0';
    attachIsImage_ = false;
    attachSize_ = 0;
    if (attachBar_) lv_obj_add_flag(attachBar_, LV_OBJ_FLAG_HIDDEN);
  }

  void setAttachment(const char *fullPath, const char *name, bool isImg, uint32_t sz) {
    strlcpy(attachPath_, fullPath, sizeof(attachPath_));
    strlcpy(attachName_, name, sizeof(attachName_));
    attachIsImage_ = isImg;
    attachSize_ = sz;
    if (attachLbl_ && attachBar_) {
      char s[24], line[110];
      fmtSize(sz, s, sizeof(s));
      snprintf(line, sizeof(line), "%s %s (%s)", isImg ? LV_SYMBOL_IMAGE : LV_SYMBOL_FILE, attachName_, s);
      lv_label_set_text(attachLbl_, line);
      lv_obj_clear_flag(attachBar_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void onInputFocus(lv_event_t *e) {
    if (!page_) return;
    lv_coord_t full = lv_obj_get_height(root_) - Ui::kHeaderH;
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      lv_area_t a;
      lv_obj_get_coords(root_, &a);
      lv_coord_t overlap = a.y2 + 1 - (LV_VER_RES - Keyboard::kHeight);
      if (overlap > 0) lv_obj_set_height(page_, full - overlap);
    } else {
      lv_obj_set_height(page_, full);
    }
    lv_obj_update_layout(page_);
    scrollToEnd();
  }

  void scrollToEnd() {
    if (!list_) return;
    lv_obj_update_layout(list_);
    lv_obj_scroll_to_y(list_, LV_COORD_MAX, LV_ANIM_OFF);
  }

  void appendMsg(bool user, bool error, const char *text) {
    if (!msgs_ || !text || !text[0]) return;
    if (msgCount_ >= kMaxMsgs) {
      memmove(msgs_, msgs_ + 1, sizeof(Msg) * (kMaxMsgs - 1));
      msgCount_ = kMaxMsgs - 1;
    }
    Msg &m = msgs_[msgCount_++];
    m.user = user;
    m.error = error;
    strlcpy(m.text, text, sizeof(m.text));
    rebuildChat();
  }

  void rebuildChat() {
    if (!list_) return;
    lv_obj_clean(list_);
    if (msgCount_ == 0) {
      lv_obj_t *card = Ui::card(list_);
      lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(card, 6, 0);
      Ui::labelWrap(card, "Cloud AI Assistant", Theme::title());
      if (!activeKey()[0]) {
        Ui::labelWrap(card,
                      "Runs in the cloud via Google Gemini or NVIDIA NIM.\n\n"
                      "Tap the gear icon above to pick a provider, load all models for your key, "
                      "or import /sd/ai_key.txt. Tap + to attach photos or files.",
                      Theme::muted());
        Ui::button(
            card, "Set up API key", true, [](void *ud) { static_cast<AiAssistantApp *>(ud)->openSettings(); }, this);
      } else {
        char info[160];
        snprintf(info, sizeof(info), "Ready with %s (%s). Type a question or tap + to attach a photo or file.",
                 providerName(), activeModel());
        Ui::labelWrap(card, info, Theme::muted());
      }
      return;
    }

    for (int i = 0; i < msgCount_; ++i) {
      const Msg &m = msgs_[i];
      lv_obj_t *line = Ui::row(list_, 0);
      lv_obj_set_flex_align(line, m.user ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                            LV_FLEX_ALIGN_START);
      lv_obj_t *b = lv_obj_create(line);
      lv_obj_remove_style_all(b);
      lv_obj_add_style(b, m.user ? Theme::accent() : Theme::tile(), 0);
      lv_obj_set_style_radius(b, 14, 0);
      lv_obj_set_style_pad_all(b, 9, 0);
      lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
      lv_obj_set_style_max_width(b, 252, 0);
      lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);

      lv_obj_t *lbl = Ui::label(b, m.text, m.error ? Theme::error() : nullptr);
      lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
      lv_point_t sz;
      lv_txt_get_size(&sz, m.text, lv_obj_get_style_text_font(lbl, 0),
                      lv_obj_get_style_text_letter_space(lbl, 0), lv_obj_get_style_text_line_space(lbl, 0),
                      LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      lv_coord_t maxW = 234;
      lv_obj_set_width(lbl, sz.x + 2 < maxW ? sz.x + 2 : maxW);
      if (m.user) lv_obj_set_style_text_color(lbl, Theme::pal().ink, 0);
    }
    scrollToEnd();
  }

  void onSendOrCancel() {
    if (reqId_) {
      NetService::cancel(reqId_);
      reqId_ = 0;
      setSendBusy(false);
      updateStatus();
      Toast::info("Request cancelled");
      return;
    }
    if (!input_) return;
    const char *raw = lv_textarea_get_text(input_);
    char text[404];
    strlcpy(text, raw ? raw : "", sizeof(text));
    trimWhitespace(text);

    bool hasAtt = attachPath_[0] != '\0';
    if (!text[0] && !hasAtt) return;
    if (!text[0] && hasAtt) {
      strlcpy(text, attachIsImage_ ? "Describe this image." : "Summarize and explain this file.", sizeof(text));
    }

    if (!activeKey()[0]) {
      Toast::show(ToastKind::Warning, "Set your API key first");
      openSettings();
      return;
    }
    if (!SystemState::snapshot().wifiConnected) {
      Toast::show(ToastKind::Warning, "Connect to Wi-Fi first");
      return;
    }

    lv_textarea_set_text(input_, "");
    Keyboard::hide();

    char bubble[500];
    if (hasAtt) {
      snprintf(bubble, sizeof(bubble), "[%s: %s]\n%s", attachIsImage_ ? "Photo" : "File", attachName_, text);
    } else {
      strlcpy(bubble, text, sizeof(bubble));
    }
    appendMsg(true, false, bubble);
    sendCloudRequest();
  }

  void sendCloudRequest() {
    char url[220];
    char authName[32];
    char authVal[200];
    if (!oslogic::aichat::buildUrl(provider_, activeModel(), url, sizeof(url)) ||
        !oslogic::aichat::buildAuthHeader(provider_, activeKey(), authName, sizeof(authName), authVal,
                                          sizeof(authVal))) {
      appendMsg(false, true, "Invalid provider or model setting.");
      return;
    }

    Turn turns[kContextMsgs];
    int nTurns = 0;
    int start = msgCount_ > kContextMsgs ? msgCount_ - kContextMsgs : 0;
    for (int i = start; i < msgCount_ && nTurns < kContextMsgs; ++i) {
      if (msgs_[i].error) continue;
      turns[nTurns++] = Turn{msgs_[i].user, msgs_[i].text};
    }
    if (nTurns == 0) return;

    char *attBuf = nullptr;
    size_t attLen = 0;
    Attachment att{};
    bool useAtt = false;
    if (attachPath_[0]) {
      size_t cap = attachIsImage_ ? kMaxImageAttachBytes : kMaxTextAttachBytes;
      attBuf = Storage::readAll(attachPath_, &attLen, cap);
      if (!attBuf || attLen == 0) {
        if (attBuf) heap_caps_free(attBuf);
        clearAttachment();
        appendMsg(false, true, "Could not read attached file.");
        return;
      }
      att.mimeType = attachIsImage_ ? imageMimeType(attachName_) : nullptr;
      att.name = attachName_;
      att.data = reinterpret_cast<const uint8_t *>(attBuf);
      att.len = attLen;
      useAtt = true;
      clearAttachment();
    }

    size_t reqCap = kReqBufCap;
    if (useAtt) {
      reqCap += attachIsImage_ ? (attLen * 4 / 3 + 2048) : (attLen * 2 + 1024);
    }
    char *body = static_cast<char *>(heap_caps_malloc(reqCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!body) {
      if (attBuf) heap_caps_free(attBuf);
      appendMsg(false, true, "Out of memory");
      return;
    }
    size_t bodyLen = oslogic::aichat::buildRequestBody(provider_, activeModel(), turns, nTurns, body, reqCap,
                                                       useAtt ? &att : nullptr);
    if (attBuf) heap_caps_free(attBuf);
    if (!bodyLen) {
      heap_caps_free(body);
      appendMsg(false, true, "Message or attachment too large. Clear chat and retry.");
      return;
    }

    reqId_ = netPostJson(url, authName, authVal, body, kRespBufCap, kTimeoutMs);
    heap_caps_free(body);
    if (!reqId_) {
      appendMsg(false, true, "Could not start network request.");
      return;
    }
    setSendBusy(true);
    updateStatus();
  }

  // ------------------------------------------------------------ attachment picker
  void openAttachPicker(const char *dir) {
    Keyboard::hide();
    Ui::closeModal();
    if (!pickEntries_) {
      pickEntries_ = static_cast<DirEntry *>(heap_caps_calloc(kMaxPickEntries, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    }
    if (!pickEntries_) {
      Toast::error("Out of memory");
      return;
    }

    if (!dir) {
      pickTab_ = 0;
      if (Storage::sdMounted() && Storage::isDir(SD_ROOT "/photos")) strlcpy(pickDir_, SD_ROOT "/photos", sizeof(pickDir_));
      else strlcpy(pickDir_, FS_ROOT "/photos", sizeof(pickDir_));
    } else {
      strlcpy(pickDir_, dir, sizeof(pickDir_));
    }

    lv_obj_t *col = Ui::sheet("Attach photo or file", 420);

    static const char *const kTabs[] = {"Photos", "SD card", "Internal"};
    Ui::tabs(
        col, kTabs, 3, pickTab_,
        [](void *ud, int idx) {
          auto *self = static_cast<AiAssistantApp *>(ud);
          self->pickTab_ = idx;
          if (idx == 0) {
            if (Storage::sdMounted() && Storage::isDir(SD_ROOT "/photos"))
              strlcpy(self->pickDir_, SD_ROOT "/photos", sizeof(self->pickDir_));
            else strlcpy(self->pickDir_, FS_ROOT "/photos", sizeof(self->pickDir_));
          } else if (idx == 1) {
            strlcpy(self->pickDir_, SD_ROOT, sizeof(self->pickDir_));
          } else {
            strlcpy(self->pickDir_, FS_ROOT, sizeof(self->pickDir_));
          }
          lv_async_call(asyncOpenAttach, self);
        },
        this);

    Ui::label(col, pickDir_, Theme::small());

    if (pickTab_ == 1 && !Storage::sdMounted()) {
      Ui::labelWrap(col, "No SD card mounted. Insert a card and remount in Settings > Storage.", Theme::muted());
      return;
    }

    const char *rootBound = strncmp(pickDir_, SD_ROOT, strlen(SD_ROOT)) == 0 ? SD_ROOT : FS_ROOT;
    if (strcmp(pickDir_, rootBound) != 0) {
      Ui::RowOpts up;
      up.symbol = LV_SYMBOL_LEFT;
      up.subtitle = "Parent folder";
      Ui::listRow(
          col, "..", up,
          [](void *ud) {
            auto *self = static_cast<AiAssistantApp *>(ud);
            const char *rb = strncmp(self->pickDir_, SD_ROOT, strlen(SD_ROOT)) == 0 ? SD_ROOT : FS_ROOT;
            char *slash = strrchr(self->pickDir_, '/');
            if (!slash || (size_t)(slash - self->pickDir_) < strlen(rb)) strlcpy(self->pickDir_, rb, sizeof(self->pickDir_));
            else *slash = 0;
            lv_async_call(asyncOpenAttach, self);
          },
          this);
    }

    pickCount_ = Storage::listDir(pickDir_, pickEntries_, kMaxPickEntries);
    if (pickCount_ < 0) pickCount_ = 0;

    int shown = 0;
    for (int i = 0; i < pickCount_; ++i) {
      const DirEntry &e = pickEntries_[i];
      bool img = !e.isDir && isImageFile(e.name);
      bool txt = !e.isDir && isAttachableText(e.name);
      if (!e.isDir && !img && !txt) continue;

      char sub[48];
      if (e.isDir) {
        strlcpy(sub, "Folder", sizeof(sub));
      } else {
        char sz[20];
        fmtSize(e.size, sz, sizeof(sz));
        snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %s", img ? "Photo" : "Text file", sz);
      }
      Ui::RowOpts o;
      o.symbol = e.isDir ? LV_SYMBOL_DIRECTORY : (img ? LV_SYMBOL_IMAGE : LV_SYMBOL_FILE);
      o.subtitle = sub;
      o.chevron = e.isDir;
      o.accentIcon = e.isDir || img;
      pickCtx_[i] = {this, i};
      Ui::listRow(
          col, e.name, o,
          [](void *ud) {
            auto *c = static_cast<IdxCtx *>(ud);
            c->self->onPickEntry(c->idx);
          },
          &pickCtx_[i]);
      ++shown;
    }

    if (shown == 0) {
      Ui::labelWrap(col, "No photos (.jpg, .png) or text files found here.", Theme::muted());
    }
  }

  void onPickEntry(int idx) {
    if (!pickEntries_ || idx < 0 || idx >= pickCount_) return;
    const DirEntry &e = pickEntries_[idx];
    char full[256];
    Storage::joinPath(full, sizeof(full), pickDir_, e.name);
    if (e.isDir) {
      if (strlen(full) >= sizeof(pickDir_)) {
        Toast::warning("Folder path too long");
        return;
      }
      strlcpy(pickDir_, full, sizeof(pickDir_));
      lv_async_call(asyncOpenAttach, this);
      return;
    }
    bool img = isImageFile(e.name);
    size_t maxSz = img ? kMaxImageAttachBytes : kMaxTextAttachBytes;
    if (e.size == 0) {
      Toast::warning("File is empty");
      return;
    }
    if (e.size > maxSz) {
      char msg[80];
      snprintf(msg, sizeof(msg), "%s is too large (max %u KB)", img ? "Photo" : "File", (unsigned)(maxSz / 1024));
      Toast::warning(msg);
      return;
    }
    setAttachment(full, e.name, img, e.size);
    Ui::closeModal();
    Toast::success(img ? "Photo attached" : "File attached");
  }

  // ------------------------------------------------------------ settings sheet
  void openSettings() {
    Keyboard::hide();
    lv_obj_t *col = Ui::sheet("AI Settings", 400);

    static const char *const kProvs[] = {"Google", "NVIDIA"};
    Ui::tabs(
        col, kProvs, 2, provider_ == Provider::Google ? 0 : 1,
        [](void *ud, int idx) {
          auto *self = static_cast<AiAssistantApp *>(ud);
          Provider next = (idx == 1) ? Provider::Nvidia : Provider::Google;
          if (next != self->provider_) {
            self->provider_ = next;
            self->modelCount_ = 0;
            self->saveConfig();
            self->updateStatus();
            if (self->msgCount_ == 0) self->rebuildChat();
          }
          Ui::closeModal();
          lv_async_call(asyncOpenSettings, self);
        },
        this);

    char masked[32];
    maskKey(activeKey(), masked, sizeof(masked));
    Ui::RowOpts keyOpt;
    keyOpt.symbol = LV_SYMBOL_EDIT;
    keyOpt.subtitle = masked;
    keyOpt.chevron = true;
    Ui::listRow(
        col, provider_ == Provider::Google ? "Google API key" : "NVIDIA API key", keyOpt,
        [](void *ud) {
          auto *self = static_cast<AiAssistantApp *>(ud);
          Ui::closeModal();
          Ui::prompt(
              self->provider_ == Provider::Google ? "Google Gemini API key" : "NVIDIA API key", self->activeKey(),
              "Save",
              [](void *u, const char *val) {
                auto *s = static_cast<AiAssistantApp *>(u);
                char *dst = s->provider_ == Provider::Google ? s->googleKey_ : s->nvidiaKey_;
                size_t cap = s->provider_ == Provider::Google ? sizeof(s->googleKey_) : sizeof(s->nvidiaKey_);
                strlcpy(dst, val ? val : "", cap);
                trimWhitespace(dst);
                s->modelCount_ = 0;
                s->saveConfig();
                s->updateStatus();
                if (s->msgCount_ == 0) s->rebuildChat();
                Toast::show(ToastKind::Success, dst[0] ? "API key saved" : "API key cleared");
              },
              self, Ui::InputKind::Text);
        },
        this);

    Ui::RowOpts impOpt;
    impOpt.symbol = LV_SYMBOL_SD_CARD;
    impOpt.subtitle = provider_ == Provider::Google ? "Reads /sd/google_key.txt or ai_key.txt"
                                                    : "Reads /sd/nvidia_key.txt or ai_key.txt";
    Ui::listRow(
        col, "Import key from file", impOpt,
        [](void *ud) { static_cast<AiAssistantApp *>(ud)->importKeyFromFile(); }, this);

    Ui::RowOpts modOpt;
    modOpt.symbol = LV_SYMBOL_SETTINGS;
    modOpt.subtitle = activeModel();
    modOpt.chevron = true;
    Ui::listRow(
        col, "Model", modOpt,
        [](void *ud) { static_cast<AiAssistantApp *>(ud)->openModelPicker(); }, this);

    Ui::button(
        col, "Clear chat history", false,
        [](void *ud) {
          auto *self = static_cast<AiAssistantApp *>(ud);
          self->msgCount_ = 0;
          self->rebuildChat();
          self->updateStatus();
          Ui::closeModal();
          Toast::info("Chat cleared");
        },
        this);
  }

  // ------------------------------------------------------------ live model picker
  void openModelPicker() {
    Ui::closeModal();
    lv_obj_t *col = Ui::sheet(provider_ == Provider::Google ? "Google models" : "NVIDIA models", 430);

    modelFilter_ = Ui::input(col, "Filter models...", Ui::InputKind::Text, 60);
    lv_textarea_set_one_line(modelFilter_, true);
    lv_obj_set_width(modelFilter_, lv_pct(100));
    lv_obj_add_event_cb(
        modelFilter_,
        [](lv_event_t *e) {
          auto *self = static_cast<AiAssistantApp *>(lv_event_get_user_data(e));
          lv_async_call(asyncFilterModels, self);
        },
        LV_EVENT_VALUE_CHANGED, this);

    lv_obj_t *btnRow = Ui::row(col, 6);
    lv_obj_set_width(btnRow, lv_pct(100));
    lv_obj_t *rb = Ui::button(
        btnRow, LV_SYMBOL_REFRESH " Refresh", false,
        [](void *ud) { static_cast<AiAssistantApp *>(ud)->fetchModels(); }, this);
    lv_obj_set_flex_grow(rb, 1);
    lv_obj_t *cb = Ui::button(
        btnRow, "Custom ID", false,
        [](void *ud) {
          Ui::closeModal();
          static_cast<AiAssistantApp *>(ud)->promptCustomModel();
        },
        this);
    lv_obj_set_flex_grow(cb, 1);

    modelStatus_ = Ui::label(col, "", Theme::small());
    lv_obj_set_width(modelStatus_, lv_pct(100));
    lv_label_set_long_mode(modelStatus_, LV_LABEL_LONG_WRAP);

    modelList_ = Ui::column(col, 4);
    lv_obj_set_width(modelList_, lv_pct(100));
    lv_obj_set_height(modelList_, LV_SIZE_CONTENT);
    lv_obj_clear_flag(modelList_, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_add_event_cb(
        modelList_,
        [](lv_event_t *e) {
          auto *self = static_cast<AiAssistantApp *>(lv_event_get_user_data(e));
          self->modelList_ = nullptr;
          self->modelFilter_ = nullptr;
          self->modelStatus_ = nullptr;
        },
        LV_EVENT_DELETE, this);

    if (!activeKey()[0]) {
      lv_label_set_text(modelStatus_, "Set your API key first to load all available models, or tap Custom ID.");
      return;
    }

    if (modelCount_ > 0 && modelsProvider_ == provider_) {
      populateModelList();
    } else {
      fetchModels();
    }
  }

  void fetchModels() {
    if (!activeKey()[0]) {
      Toast::warning("Set your API key first");
      return;
    }
    if (!SystemState::snapshot().wifiConnected) {
      if (modelStatus_) lv_label_set_text(modelStatus_, "Wi-Fi offline. Connect to load live models.");
      Toast::warning("Connect to Wi-Fi first");
      return;
    }
    if (modelsReqId_) {
      NetService::cancel(modelsReqId_);
      modelsReqId_ = 0;
    }
    char url[160], authName[32], authVal[200];
    if (!oslogic::aichat::buildModelsUrl(provider_, url, sizeof(url)) ||
        !oslogic::aichat::buildAuthHeader(provider_, activeKey(), authName, sizeof(authName), authVal,
                                          sizeof(authVal))) {
      Toast::error("Invalid API key");
      return;
    }
    modelsReqId_ = netGetAuth(url, authName, authVal, ParseKind::Json, kModelsRespCap, 20000);
    if (!modelsReqId_) {
      if (modelStatus_) lv_label_set_text(modelStatus_, "Could not start network request.");
      return;
    }
    if (modelStatus_) {
      char s[64];
      snprintf(s, sizeof(s), "Loading all models from %s...", providerName());
      lv_label_set_text(modelStatus_, s);
    }
    if (modelList_) lv_obj_clean(modelList_);
  }

  void onModelsResult(const UiEvent &ev) {
    modelsReqId_ = 0;
    if (ev.i0 < 0) {
      if (ev.i0 != NetService::kErrCancelled) {
        if (modelStatus_) lv_label_set_text(modelStatus_, NetService::errorText(ev.i0));
        Toast::error(NetService::errorText(ev.i0));
      }
      return;
    }
    if (ev.i0 >= 400) {
      char msg[96];
      snprintf(msg, sizeof(msg), "Could not load models (HTTP %ld). Check your API key.", (long)ev.i0);
      if (modelStatus_) lv_label_set_text(modelStatus_, msg);
      return;
    }
    const char *body = static_cast<const char *>(ev.payload);
    if (!body || ev.len == 0 || !models_) {
      if (modelStatus_) lv_label_set_text(modelStatus_, "Empty model list from server.");
      return;
    }
    int n = oslogic::aichat::extractModels(provider_, body, ev.len, models_, kMaxModels);
    if (n > 1) qsort(models_, (size_t)n, 80, cmpModelId);
    modelCount_ = n;
    modelsProvider_ = provider_;
    if (modelList_) populateModelList();
  }

  void populateModelList() {
    if (!modelList_ || !models_) return;
    lv_obj_clean(modelList_);
    const char *q = modelFilter_ ? lv_textarea_get_text(modelFilter_) : "";
    int matched = 0;
    int shown = 0;
    for (int i = 0; i < modelCount_; ++i) {
      if (!containsNoCase(models_[i], q)) continue;
      ++matched;
      if (shown >= kMaxModelRows) continue;
      bool cur = strcmp(models_[i], activeModel()) == 0;
      Ui::RowOpts o;
      o.symbol = cur ? LV_SYMBOL_OK : LV_SYMBOL_RIGHT;
      o.accentIcon = cur;
      modelCtx_[shown] = {this, i};
      Ui::listRow(
          modelList_, models_[i], o,
          [](void *ud) {
            auto *c = static_cast<IdxCtx *>(ud);
            auto *self = c->self;
            if (!self->models_ || c->idx < 0 || c->idx >= self->modelCount_) return;
            if (self->provider_ == Provider::Google)
              strlcpy(self->googleModel_, self->models_[c->idx], sizeof(self->googleModel_));
            else
              strlcpy(self->nvidiaModel_, self->models_[c->idx], sizeof(self->nvidiaModel_));
            self->saveConfig();
            self->updateStatus();
            if (self->msgCount_ == 0) self->rebuildChat();
            Ui::closeModal();
            Toast::success("Model selected");
          },
          &modelCtx_[shown]);
      ++shown;
    }
    if (modelStatus_) {
      char s[96];
      if (modelCount_ == 0) strlcpy(s, "No models returned for this API key.", sizeof(s));
      else if (matched == 0) strlcpy(s, "No models match your filter.", sizeof(s));
      else if (matched > shown)
        snprintf(s, sizeof(s), "Showing %d of %d matching models (type to filter)", shown, matched);
      else snprintf(s, sizeof(s), "%d model%s available", matched, matched == 1 ? "" : "s");
      lv_label_set_text(modelStatus_, s);
    }
  }

  void promptCustomModel() {
    Ui::prompt(
        "Model ID", activeModel(), "Save",
        [](void *ud, const char *val) {
          auto *self = static_cast<AiAssistantApp *>(ud);
          char tmp[80];
          strlcpy(tmp, val ? val : "", sizeof(tmp));
          trimWhitespace(tmp);
          if (!tmp[0]) return;
          if (self->provider_ == Provider::Google) strlcpy(self->googleModel_, tmp, sizeof(self->googleModel_));
          else strlcpy(self->nvidiaModel_, tmp, sizeof(self->nvidiaModel_));
          self->saveConfig();
          self->updateStatus();
          if (self->msgCount_ == 0) self->rebuildChat();
          Toast::show(ToastKind::Success, "Model updated");
        },
        this, Ui::InputKind::Text);
  }

  void importKeyFromFile() {
    const char *specific = provider_ == Provider::Google ? "google_key.txt" : "nvidia_key.txt";
    char paths[4][48];
    snprintf(paths[0], sizeof(paths[0]), SD_ROOT "/%s", specific);
    snprintf(paths[1], sizeof(paths[1]), SD_ROOT "/ai_key.txt");
    snprintf(paths[2], sizeof(paths[2]), FS_ROOT "/%s", specific);
    snprintf(paths[3], sizeof(paths[3]), FS_ROOT "/ai_key.txt");

    char *buf = nullptr;
    const char *found = nullptr;
    for (int i = 0; i < 4 && !buf; ++i) {
      size_t len = 0;
      buf = Storage::readAll(paths[i], &len, 512);
      if (buf) found = paths[i];
    }
    if (!buf) {
      Toast::show(ToastKind::Error, "No key file found on SD or flash");
      return;
    }
    trimWhitespace(buf);
    if (!buf[0]) {
      heap_caps_free(buf);
      Toast::show(ToastKind::Error, "Key file is empty");
      return;
    }
    if (provider_ == Provider::Google) strlcpy(googleKey_, buf, sizeof(googleKey_));
    else strlcpy(nvidiaKey_, buf, sizeof(nvidiaKey_));
    heap_caps_free(buf);
    modelCount_ = 0;
    saveConfig();
    updateStatus();
    if (msgCount_ == 0) rebuildChat();
    Ui::closeModal();
    char msg[80];
    snprintf(msg, sizeof(msg), "Imported key from %s", found);
    Toast::show(ToastKind::Success, msg);
  }
};
} // namespace

AppBase *createAiAssistantApp() { return new (std::nothrow) AiAssistantApp(); }
