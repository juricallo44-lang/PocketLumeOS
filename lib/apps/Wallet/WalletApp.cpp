#include "WalletApp.h"

#include <ctype.h>
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "Settings.h"
#include "Storage.h"
#include "TimeService.h"
#include "Toast.h"
#include "os_logic/misc.h"

namespace {
constexpr int kMax = 1000;
constexpr int kRowsMax = 120;
constexpr const char *kPath = FS_ROOT "/wallet.json";
// Montserrat has no euro/pound glyphs, so currencies are shown as text.
const char *const kCurrency[] = {"$", "EUR", "L", "GBP", "CHF", "USD"};
constexpr int kCurrencyCount = 6;
const char *const kExpenseCat[] = {"Food", "Transport", "Housing", "Bills", "Shopping", "Health", "Fun", "Other"};
constexpr int kExpenseCount = 8;
const char *const kIncomeCat[] = {"Salary", "Gift", "Sale", "Refund", "Other"};
constexpr int kIncomeCount = 5;

struct Tx {
  uint32_t id;
  int64_t cents; // always positive
  bool income;
  uint8_t cat;
  time_t when;
  char note[40];
};

const char *catName(const Tx &t) {
  return t.income ? kIncomeCat[t.cat % kIncomeCount] : kExpenseCat[t.cat % kExpenseCount];
}

class WalletApp : public AppBase {
public:
  AppId id() const override { return AppId::Wallet; }
  const char *title() const override { return "Wallet"; }

  ~WalletApp() override { heap_caps_free(tx_); }

  void onCreate(lv_obj_t *root, const Intent &) override {
    tx_ = static_cast<Tx *>(heap_caps_calloc(kMax, sizeof(Tx), MALLOC_CAP_SPIRAM));
    currency_ = Settings::get().currency % kCurrencyCount;
    load();
    struct tm now;
    TimeService::displayDate(now);
    year_ = now.tm_year + 1900;
    month_ = now.tm_mon;
    Ui::header(root, "Wallet", LV_SYMBOL_PLUS, [](void *ud) { static_cast<WalletApp *>(ud)->edit(-1); }, this);
    body_ = Ui::body(root);
    refresh();
  }

  void onDestroy() override { lv_async_call_cancel(asyncRefresh, this); }

private:
  struct RowCtx {
    WalletApp *app;
    int idx;
  };
  lv_obj_t *body_ = nullptr;
  Tx *tx_ = nullptr;
  int count_ = 0;
  uint32_t nextId_ = 1;
  int currency_ = 0;
  int year_ = 2026;
  int month_ = 0;
  RowCtx ctx_[kRowsMax];
  // editor
  int editIdx_ = -1;
  bool editIncome_ = false;
  int editCat_ = 0;
  time_t editWhen_ = 0;
  lv_obj_t *editAmount_ = nullptr;
  lv_obj_t *editNote_ = nullptr;
  lv_obj_t *editCatDd_ = nullptr;
  lv_obj_t *editDateBtn_ = nullptr;

  // ------------------------------------------------------------ storage
  void load() {
    count_ = 0;
    if (!tx_) return;
    JsonDocument doc(Json::psram());
    Storage::loadJson(kPath, doc);
    for (JsonObject o : doc["items"].as<JsonArray>()) {
      if (count_ >= kMax) break;
      Tx &t = tx_[count_++];
      t.id = o["id"] | 0u;
      t.cents = o["c"] | (int64_t)0;
      if (t.cents < 0) t.cents = -t.cents;
      t.income = o["i"] | false;
      t.cat = (uint8_t)(o["k"] | 0);
      t.when = (time_t)(o["w"] | 0LL);
      strlcpy(t.note, o["n"] | "", sizeof(t.note));
      if (t.id >= nextId_) nextId_ = t.id + 1;
    }
  }

  void save() {
    JsonDocument doc(Json::psram());
    JsonArray arr = doc["items"].to<JsonArray>();
    for (int i = 0; i < count_; ++i) {
      JsonObject o = arr.add<JsonObject>();
      o["id"] = tx_[i].id;
      o["c"] = tx_[i].cents;
      o["i"] = tx_[i].income;
      o["k"] = tx_[i].cat;
      o["w"] = (long long)tx_[i].when;
      if (tx_[i].note[0]) o["n"] = tx_[i].note;
    }
    if (!Storage::saveJson(kPath, doc)) Toast::error("Could not save the wallet");
  }

  void money(int64_t cents, char *out, size_t cap, bool sign = false) const {
    char num[32];
    oslogic::formatCents(cents < 0 ? -cents : cents, num, sizeof(num), true);
    const char *cur = kCurrency[currency_];
    bool word = isalpha((unsigned char)cur[0]);
    snprintf(out, cap, "%s%s%s%s", cents < 0 ? "-" : (sign && cents > 0 ? "+" : ""), cur, word ? " " : "", num);
  }

  bool inMonth(const Tx &t) const {
    struct tm tm;
    TimeService::localFrom(t.when, tm);
    return tm.tm_year + 1900 == year_ && tm.tm_mon == month_;
  }

  // ------------------------------------------------------------ main view
  void refresh() {
    lv_obj_clean(body_);
    if (!tx_) {
      Ui::labelWrap(body_, "Not enough memory to open Wallet.", Theme::error());
      return;
    }
    int64_t balance = 0, inc = 0, exp = 0;
    int64_t byCat[kExpenseCount] = {0};
    for (int i = 0; i < count_; ++i) {
      balance += tx_[i].income ? tx_[i].cents : -tx_[i].cents;
      if (!inMonth(tx_[i])) continue;
      if (tx_[i].income) inc += tx_[i].cents;
      else {
        exp += tx_[i].cents;
        byCat[tx_[i].cat % kExpenseCount] += tx_[i].cents;
      }
    }
    char b[40];
    money(balance, b, sizeof(b));
    Kit::valueCard(body_, "Balance", b, true);

    // month selector
    lv_obj_t *ms = Ui::row(body_, 8);
    lv_obj_set_width(ms, lv_pct(100));
    lv_obj_set_flex_align(ms, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::iconButton(ms, LV_SYMBOL_LEFT, [](void *ud) { static_cast<WalletApp *>(ud)->stepMonth(-1); }, this);
    char mt[32];
    snprintf(mt, sizeof(mt), "%s %d", TimeService::monthName(month_), year_);
    Ui::label(ms, mt, Theme::title());
    Ui::iconButton(ms, LV_SYMBOL_RIGHT, [](void *ud) { static_cast<WalletApp *>(ud)->stepMonth(1); }, this);

    lv_obj_t *sum = Ui::card(body_);
    lv_obj_set_height(sum, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sum, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(sum, 4, 0);
    money(inc, b, sizeof(b));
    lv_obj_set_style_text_color(Kit::kvRow(sum, "Income", b), Theme::pal().success, 0);
    money(exp, b, sizeof(b));
    lv_obj_set_style_text_color(Kit::kvRow(sum, "Expenses", b), Theme::pal().error, 0);
    money(inc - exp, b, sizeof(b), true);
    lv_obj_t *net = Kit::kvRow(sum, "Net", b);
    lv_obj_set_style_text_color(net, inc - exp >= 0 ? Theme::pal().success : Theme::pal().error, 0);

    if (exp > 0) {
      Ui::sectionTitle(body_, "Spending by category");
      lv_obj_t *cc = Ui::card(body_);
      lv_obj_set_height(cc, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(cc, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(cc, 6, 0);
      int64_t mx = 0;
      for (int64_t v : byCat)
        if (v > mx) mx = v;
      for (int pass = 0; pass < kExpenseCount; ++pass) { // largest first
        int best = -1;
        for (int c = 0; c < kExpenseCount; ++c)
          if (byCat[c] > 0 && (best < 0 || byCat[c] > byCat[best])) best = c;
        if (best < 0) break;
        char v[40];
        money(byCat[best], v, sizeof(v));
        Kit::kvRow(cc, kExpenseCat[best], v);
        lv_obj_t *bar = lv_bar_create(cc);
        lv_obj_set_size(bar, lv_pct(100), 8);
        lv_bar_set_range(bar, 0, 1000);
        lv_bar_set_value(bar, (int32_t)(byCat[best] * 1000 / mx), LV_ANIM_OFF);
        lv_obj_set_style_bg_color(bar, Theme::pal().bg, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, Theme::pal().accent, LV_PART_INDICATOR);
        byCat[best] = 0;
      }
    }

    Ui::sectionTitle(body_, "Transactions");
    int shown = 0;
    // newest first: walk the array and pick the month's items ordered by time
    int16_t *order = static_cast<int16_t *>(heap_caps_malloc(sizeof(int16_t) * kMax, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    int n = 0;
    if (order) {
      for (int i = 0; i < count_; ++i)
        if (inMonth(tx_[i])) order[n++] = (int16_t)i;
      for (int a = 1; a < n; ++a) {
        int16_t v = order[a];
        int k = a - 1;
        while (k >= 0 && tx_[order[k]].when < tx_[v].when) {
          order[k + 1] = order[k];
          --k;
        }
        order[k + 1] = v;
      }
    }
    for (int k = 0; k < n && shown < kRowsMax; ++k, ++shown) {
      const Tx &t = tx_[order[k]];
      struct tm tm;
      TimeService::localFrom(t.when, tm);
      char d[24], sub[80], amt[40];
      TimeService::formatDate(d, sizeof(d), tm);
      snprintf(sub, sizeof(sub), "%s%s%s", d, t.note[0] ? " \xE2\x80\xA2 " : "", t.note);
      money(t.income ? t.cents : -t.cents, amt, sizeof(amt), true);
      ctx_[shown] = RowCtx{this, order[k]};
      Ui::RowOpts o;
      o.symbol = t.income ? LV_SYMBOL_DOWNLOAD : LV_SYMBOL_UPLOAD;
      o.subtitle = sub;
      o.right = amt;
      lv_obj_t *row = Ui::listRow(body_, catName(t), o,
                                  [](void *ud) {
                                    RowCtx *c = static_cast<RowCtx *>(ud);
                                    c->app->edit(c->idx);
                                  },
                                  &ctx_[shown]);
      lv_obj_set_style_text_color(Ui::rowRight(row), t.income ? Theme::pal().success : Theme::pal().text, 0);
    }
    if (order) heap_caps_free(order);
    if (!n) Ui::labelWrap(body_, "No transactions this month. Tap + to add one.", Theme::muted());
    else if (n > shown) Ui::label(body_, "Showing the newest 120 of this month.", Theme::small());

    Ui::sectionTitle(body_, "Currency");
    char opts[64] = "";
    for (int c = 0; c < kCurrencyCount; ++c) {
      if (c) strlcat(opts, "\n", sizeof(opts));
      strlcat(opts, kCurrency[c], sizeof(opts));
    }
    Ui::dropdown(body_, opts, currency_,
                 [](void *ud, int c) {
                   WalletApp *self = static_cast<WalletApp *>(ud);
                   self->currency_ = c;
                   Settings::update([c](SysSettings &st) { st.currency = (uint8_t)c; });
                   lv_async_call(asyncRefresh, self);
                 },
                 this);
  }

  static void asyncRefresh(void *ud) { static_cast<WalletApp *>(ud)->refresh(); }

  void stepMonth(int d) {
    month_ += d;
    if (month_ < 0) {
      month_ = 11;
      --year_;
    } else if (month_ > 11) {
      month_ = 0;
      ++year_;
    }
    lv_async_call(asyncRefresh, this); // the arrow that was tapped is rebuilt
  }

  // ------------------------------------------------------------ editor
  void edit(int i) {
    if (i < 0 && count_ >= kMax) {
      Toast::warning("Wallet is full (1000 transactions)");
      return;
    }
    editIdx_ = i;
    editIncome_ = i >= 0 && tx_[i].income;
    editCat_ = i >= 0 ? tx_[i].cat : 0;
    if (i >= 0) editWhen_ = tx_[i].when;
    else {
      // default to today, or the 1st of the shown month when browsing another month
      struct tm now;
      TimeService::localNow(now);
      if (now.tm_year + 1900 == year_ && now.tm_mon == month_) editWhen_ = TimeService::now();
      else {
        struct tm t = {};
        t.tm_year = year_ - 1900;
        t.tm_mon = month_;
        t.tm_mday = 1;
        t.tm_hour = 12;
        t.tm_isdst = -1;
        editWhen_ = mktime(&t);
      }
    }
    lv_obj_t *box = Ui::sheet(i >= 0 ? "Edit transaction" : "New transaction", i >= 0 ? 430 : 380);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
          WalletApp *self = static_cast<WalletApp *>(lv_event_get_user_data(e));
          self->editAmount_ = self->editNote_ = self->editCatDd_ = self->editDateBtn_ = nullptr;
        },
        LV_EVENT_DELETE, this);
    static const char *const kTypes[] = {"Expense", "Income"};
    Ui::tabs(box, kTypes, 2, editIncome_ ? 1 : 0,
             [](void *ud, int k) {
               WalletApp *self = static_cast<WalletApp *>(ud);
               self->editIncome_ = k == 1;
               self->editCat_ = 0;
               self->fillCategories();
             },
             this);
    editAmount_ = Ui::input(box, "Amount, e.g. 12.50", Ui::InputKind::Decimal, 14);
    if (i >= 0) {
      char a[32];
      oslogic::formatCents(tx_[i].cents, a, sizeof(a), false);
      lv_textarea_set_text(editAmount_, a);
    }
    lv_obj_t *r = Ui::row(box, 8);
    lv_obj_set_width(r, lv_pct(100));
    editCatDd_ = Ui::dropdown(r, "-", 0, [](void *ud, int k) { static_cast<WalletApp *>(ud)->editCat_ = k; }, this);
    lv_obj_set_flex_grow(editCatDd_, 1);
    editDateBtn_ = Ui::button(r, "", false,
                              [](void *ud) {
                                WalletApp *self = static_cast<WalletApp *>(ud);
                                Kit::pickDate("Date", self->editWhen_,
                                              [](void *u, time_t t) {
                                                WalletApp *s = static_cast<WalletApp *>(u);
                                                s->editWhen_ = t;
                                                s->showDate();
                                              },
                                              self);
                              },
                              this);
    fillCategories();
    showDate();
    editNote_ = Ui::input(box, "Note (optional)", Ui::InputKind::Text, sizeof(Tx::note) - 1);
    if (i >= 0) lv_textarea_set_text(editNote_, tx_[i].note);
    lv_obj_t *save = Ui::button(box, "Save", true, [](void *ud) { static_cast<WalletApp *>(ud)->commit(); }, this);
    lv_obj_set_width(save, lv_pct(100));
    if (i >= 0) {
      lv_obj_t *del = Ui::button(box, LV_SYMBOL_TRASH " Delete", false,
                                 [](void *ud) {
                                   Ui::confirm("Delete transaction", "This transaction will be removed.", "Delete",
                                               [](void *u) { static_cast<WalletApp *>(u)->removeEditing(); }, ud, true);
                                 },
                                 this);
      lv_obj_set_width(del, lv_pct(100));
      lv_obj_set_style_text_color(del, Theme::pal().error, 0);
    } else {
      lv_event_send(editAmount_, LV_EVENT_FOCUSED, nullptr);
    }
  }

  void fillCategories() {
    if (!editCatDd_) return;
    char opts[96] = "";
    int n = editIncome_ ? kIncomeCount : kExpenseCount;
    for (int c = 0; c < n; ++c) {
      if (c) strlcat(opts, "\n", sizeof(opts));
      strlcat(opts, editIncome_ ? kIncomeCat[c] : kExpenseCat[c], sizeof(opts));
    }
    lv_dropdown_set_options(editCatDd_, opts);
    if (editCat_ >= n) editCat_ = 0;
    lv_dropdown_set_selected(editCatDd_, (uint16_t)editCat_);
  }

  void showDate() {
    if (!editDateBtn_) return;
    struct tm tm;
    TimeService::localFrom(editWhen_, tm);
    char d[24];
    TimeService::formatDate(d, sizeof(d), tm);
    Ui::setButtonText(editDateBtn_, d);
  }

  void commit() {
    if (!editAmount_) return;
    int64_t cents = 0;
    if (!oslogic::parseCents(lv_textarea_get_text(editAmount_), cents) || cents == 0) {
      Toast::warning("Enter an amount");
      return;
    }
    if (cents < 0) cents = -cents;
    if (cents > 100000000000LL) {
      Toast::warning("Amount too large");
      return;
    }
    Tx *t;
    if (editIdx_ >= 0) t = &tx_[editIdx_];
    else {
      t = &tx_[count_++];
      memset(t, 0, sizeof(*t));
      t->id = nextId_++;
    }
    t->cents = cents;
    t->income = editIncome_;
    t->cat = (uint8_t)editCat_;
    t->when = editWhen_;
    Kit::firstLine(lv_textarea_get_text(editNote_), t->note, sizeof(t->note));
    save();
    Ui::closeModal();
    refresh();
  }

  void removeEditing() {
    if (editIdx_ < 0 || editIdx_ >= count_) return;
    memmove(&tx_[editIdx_], &tx_[editIdx_ + 1], sizeof(Tx) * (size_t)(count_ - editIdx_ - 1));
    --count_;
    editIdx_ = -1;
    save();
    Ui::closeAllModals();
    refresh();
  }
};
} // namespace

AppBase *createWalletApp() { return new (std::nothrow) WalletApp(); }
