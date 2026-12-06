// Unity tests for lib/os_logic. Host: `pio test -e native`.
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/os_logic.h"

using namespace oslogic;

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- expression engine
static double ev(const char *s, double ans = 0) {
  ExprContext ctx;
  ctx.ans = ans;
  ExprResult r = evaluate(s, ctx);
  TEST_ASSERT_TRUE_MESSAGE(r.ok(), s);
  return r.value;
}

static ExprError evErr(const char *s) {
  ExprContext ctx;
  return evaluate(s, ctx).error;
}

void test_expr_precedence() {
  TEST_ASSERT_EQUAL_DOUBLE(14, ev("2+3*4"));
  TEST_ASSERT_EQUAL_DOUBLE(20, ev("(2+3)*4"));
  TEST_ASSERT_EQUAL_DOUBLE(5, ev("10-2-3"));
  TEST_ASSERT_EQUAL_DOUBLE(2, ev("8/2/2"));
  TEST_ASSERT_EQUAL_DOUBLE(512, ev("2^3^2")); // right associative
  TEST_ASSERT_EQUAL_DOUBLE(-4, ev("-2^2"));
  TEST_ASSERT_EQUAL_DOUBLE(6, ev("2(3)"));
  TEST_ASSERT_EQUAL_DOUBLE(6, ev("3sqrt(4)"));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2 * M_PI, ev("2pi"));
  TEST_ASSERT_EQUAL_DOUBLE(120, ev("5!"));
  TEST_ASSERT_EQUAL_DOUBLE(0.5, ev("50%"));
  TEST_ASSERT_EQUAL_DOUBLE(150, ev("1.5E2"));
  TEST_ASSERT_EQUAL_DOUBLE(7, ev("sqrt(16)+cbrt(27)"));
  TEST_ASSERT_EQUAL_DOUBLE(42, ev("ANS*2", 21));
  // missing closing parentheses are closed automatically, like phone calculators
  TEST_ASSERT_EQUAL_DOUBLE(2, ev("(2"));
  TEST_ASSERT_EQUAL_DOUBLE(4, ev("sqrt(16"));
  TEST_ASSERT_EQUAL_DOUBLE(9, ev("(1+2)*(1+2"));
}

void test_expr_functions_degrees() {
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, ev("sin(90)"));
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.5, ev("cos(60)"));
  ExprContext rad;
  rad.degrees = false;
  ExprResult r = evaluate("sin(pi/2)", rad);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, r.value);
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 2.0, ev("log(100)"));
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, ev("ln(e)"));
}

void test_expr_errors() {
  TEST_ASSERT_EQUAL(ExprError::Math, evErr("1/0"));
  TEST_ASSERT_EQUAL(ExprError::Math, evErr("sqrt(-1)"));
  TEST_ASSERT_EQUAL(ExprError::Math, evErr("2.5!"));
  TEST_ASSERT_EQUAL(ExprError::Syntax, evErr("2+"));
  TEST_ASSERT_EQUAL(ExprError::Syntax, evErr("()"));
  TEST_ASSERT_EQUAL(ExprError::Syntax, evErr("2)"));
  TEST_ASSERT_EQUAL(ExprError::Syntax, evErr("*3"));
  TEST_ASSERT_EQUAL(ExprError::Syntax, evErr(""));
}

void test_format_number() {
  char b[32];
  formatNumber(0.1 + 0.2, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("0.3", b);
  formatNumber(2.5, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("2.5", b);
  formatNumber(1e15, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("1E15", b);
  formatNumber(1.5e-12, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("1.5E-12", b);
  formatNumber(-0.0, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("0", b);
}

// ---------------------------------------------------------------- unit conversion
static int unitIdx(UnitCategory c, const char *sym) {
  for (int i = 0; i < unitCount(c); ++i)
    if (!strcmp(unitAt(c, i).symbol, sym)) return i;
  return -1;
}

void test_units_temperature() {
  UnitCategory T = UnitCategory::Temperature;
  int C = unitIdx(T, "C"), F = unitIdx(T, "F"), K = unitIdx(T, "K");
  TEST_ASSERT_TRUE(C >= 0 && F >= 0 && K >= 0);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 212.0, convertUnit(T, C, F, 100));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, convertUnit(T, F, C, 32));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 273.15, convertUnit(T, C, K, 0));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, -40.0, convertUnit(T, C, F, -40));
}

void test_units_other() {
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 0.621371, convertUnit(UnitCategory::Length, unitIdx(UnitCategory::Length, "km"),
                                                        unitIdx(UnitCategory::Length, "mi"), 1));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1024.0, convertUnit(UnitCategory::Data, unitIdx(UnitCategory::Data, "MiB"),
                                                      unitIdx(UnitCategory::Data, "KiB"), 1));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 100.0, convertUnit(UnitCategory::Speed, unitIdx(UnitCategory::Speed, "m/s"),
                                                     unitIdx(UnitCategory::Speed, "km/h"), 27.777777777777778));
  for (int c = 0; c < (int)UnitCategory::Count; ++c) TEST_ASSERT_TRUE(unitCount((UnitCategory)c) >= 3);
}

// ---------------------------------------------------------------- morse
void test_morse_roundtrip() {
  char m[128], t[64];
  morseEncode("SOS HELP", m, sizeof(m));
  TEST_ASSERT_EQUAL_STRING("... --- ... / .... . .-.. .--.", m);
  morseDecode(m, t, sizeof(t));
  TEST_ASSERT_EQUAL_STRING("SOS HELP", t);
  for (int i = 0; i < morseTableSize(); ++i) {
    char c = morseTableChar(i);
    TEST_ASSERT_EQUAL_CHAR(c, charForMorse(morseFor(c)));
  }
  MorseTiming tm = morseTiming(20, 20);
  TEST_ASSERT_EQUAL(60, tm.dotMs);
  TEST_ASSERT_EQUAL(180, tm.dashMs);
  MorseTiming fw = morseTiming(20, 10);
  TEST_ASSERT_EQUAL(60, fw.dotMs);
  TEST_ASSERT_TRUE(fw.charGapMs > tm.charGapMs);
}

// ---------------------------------------------------------------- bases and bits
void test_base_conversion() {
  char b[40];
  toBase(255, 16, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("FF", b);
  toBase(5, 2, b, sizeof(b), 8);
  TEST_ASSERT_EQUAL_STRING("00000101", b);
  toBase(0xFFFFFFFFu, 8, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("37777777777", b);
  uint32_t v = 0;
  TEST_ASSERT_TRUE(parseBase("ff", 16, v));
  TEST_ASSERT_EQUAL_UINT32(255, v);
  TEST_ASSERT_TRUE(parseBase("101", 2, v));
  TEST_ASSERT_EQUAL_UINT32(5, v);
  TEST_ASSERT_FALSE(parseBase("G", 16, v));
  TEST_ASSERT_FALSE(parseBase("100000000", 16, v));
  int32_t sv = 0;
  TEST_ASSERT_TRUE(parseSigned("-42", sv));
  TEST_ASSERT_EQUAL_INT32(-42, sv);
}

void test_bit_ops() {
  TEST_ASSERT_EQUAL_HEX32(3, rol32(0x80000001u, 1));
  TEST_ASSERT_EQUAL_HEX32(0x80000000u, ror32(1, 1));
  TEST_ASSERT_EQUAL_HEX32(0x12345678u, rol32(0x12345678u, 32));
  TEST_ASSERT_EQUAL(8, popcount32(0xFF));
  TEST_ASSERT_EQUAL(32, popcount32(0xFFFFFFFFu));
  TEST_ASSERT_EQUAL(-1, highestSetBit(0));
  TEST_ASSERT_EQUAL(7, highestSetBit(0x80));
  TEST_ASSERT_EQUAL(31, highestSetBit(0x80000000u));
}

// ---------------------------------------------------------------- 2048
static void row4(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t *out) {
  out[0] = a;
  out[1] = b;
  out[2] = c;
  out[3] = d;
}

void test_2048_slide_row() {
  uint32_t r[4];
  int8_t src[4];
  bool merged[4];
  bool moved = false;
  row4(2, 2, 2, 2, r);
  TEST_ASSERT_EQUAL_UINT32(8, slideRow(r, moved, src, merged));
  uint32_t e1[4] = {4, 4, 0, 0};
  TEST_ASSERT_EQUAL_UINT32_ARRAY(e1, r, 4);
  TEST_ASSERT_TRUE(moved);

  row4(2, 0, 2, 4, r);
  TEST_ASSERT_EQUAL_UINT32(4, slideRow(r, moved, src, merged));
  uint32_t e2[4] = {4, 4, 0, 0};
  TEST_ASSERT_EQUAL_UINT32_ARRAY(e2, r, 4);

  row4(4, 4, 8, 0, r); // no chain merge in one move
  slideRow(r, moved, src, merged);
  uint32_t e3[4] = {8, 8, 0, 0};
  TEST_ASSERT_EQUAL_UINT32_ARRAY(e3, r, 4);

  row4(2, 4, 8, 16, r);
  moved = true;
  TEST_ASSERT_EQUAL_UINT32(0, slideRow(r, moved, src, merged));
  TEST_ASSERT_FALSE(moved);
}

void test_2048_board() {
  Board2048 b;
  b.cell[0][0] = 2;
  b.cell[0][1] = 2;
  b.cell[0][2] = 2;
  b.cell[0][3] = 2;
  Move2048Result res = b.move(Dir2048::Right);
  TEST_ASSERT_TRUE(res.moved);
  TEST_ASSERT_EQUAL_UINT32(8, res.scoreGained);
  TEST_ASSERT_EQUAL_UINT32(4, b.cell[0][3]);
  TEST_ASSERT_EQUAL_UINT32(4, b.cell[0][2]);
  TEST_ASSERT_EQUAL_UINT32(0, b.cell[0][0]);
  TEST_ASSERT_EQUAL_UINT32(8, b.score);

  Board2048 full;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) full.cell[r][c] = ((r + c) % 2) ? 4 : 2;
  TEST_ASSERT_FALSE(full.canMove());
  TEST_ASSERT_EQUAL(0, full.emptyCount());
  TEST_ASSERT_FALSE(full.spawn(1, 1));

  Board2048 e;
  TEST_ASSERT_TRUE(e.spawn(5, 3));
  TEST_ASSERT_EQUAL(15, e.emptyCount());
  TEST_ASSERT_TRUE(e.hasValue(2));
  TEST_ASSERT_TRUE(e.spawn(0, 10));
  TEST_ASSERT_TRUE(e.hasValue(4));
}

// ---------------------------------------------------------------- Metro Run
static void runEmpty(RunState &s) {
  runReset(s, 7);
  for (auto &o : s.objs) o.active = false;
  s.spawnZ = 1e9f; // no procedural spawns during the test
}

static bool runFor(RunState &s, int steps, RunInput first) {
  for (int i = 0; i < steps && !s.dead; ++i) runStep(s, i == 0 ? first : RunInput::None);
  return s.dead;
}

void test_metrorun_collisions() {
  RunState s;
  runEmpty(s);
  runAddObject(s, false, 1, RunObstacle::Train, 3.0f, 8.0f, 0);
  TEST_ASSERT_TRUE(runFor(s, 120, RunInput::None));

  runEmpty(s); // dodge the train by changing lane
  runAddObject(s, false, 1, RunObstacle::Train, 3.0f, 8.0f, 0);
  TEST_ASSERT_FALSE(runFor(s, 120, RunInput::Left));
  TEST_ASSERT_EQUAL(0, s.lane);

  runEmpty(s); // low barrier: jump clears it, running into it does not
  runAddObject(s, false, 1, RunObstacle::LowBarrier, 2.0f, 1.0f, 0);
  TEST_ASSERT_FALSE(runFor(s, 90, RunInput::Jump));
  runEmpty(s);
  runAddObject(s, false, 1, RunObstacle::LowBarrier, 2.0f, 1.0f, 0);
  TEST_ASSERT_TRUE(runFor(s, 90, RunInput::None));

  runEmpty(s); // high barrier: slide under it
  runAddObject(s, false, 1, RunObstacle::HighBarrier, 2.0f, 1.0f, 0);
  TEST_ASSERT_FALSE(runFor(s, 90, RunInput::Slide));
  runEmpty(s);
  runAddObject(s, false, 1, RunObstacle::HighBarrier, 2.0f, 1.0f, 0);
  TEST_ASSERT_TRUE(runFor(s, 90, RunInput::Jump));

  runEmpty(s); // coins
  runAddObject(s, true, 1, RunObstacle::Train, 1.0f, 0, 0);
  runFor(s, 30, RunInput::None);
  TEST_ASSERT_EQUAL_UINT32(1, s.coins);
  TEST_ASSERT_FALSE(s.dead);
  TEST_ASSERT_TRUE(runScore(s) >= 10);
}

void test_metrorun_deterministic() {
  RunState a, b;
  runReset(a, 99);
  runReset(b, 99);
  for (int i = 0; i < 600; ++i) {
    RunInput in = (i % 97 == 0) ? RunInput::Jump : RunInput::None;
    runStep(a, in);
    runStep(b, in);
  }
  TEST_ASSERT_EQUAL(a.dead, b.dead);
  TEST_ASSERT_EQUAL_FLOAT(a.distance, b.distance);
  TEST_ASSERT_EQUAL_UINT32(a.coins, b.coins);
}

// ---------------------------------------------------------------- T9
void test_t9() {
  TEST_ASSERT_EQUAL_CHAR('2', t9Digit('a'));
  TEST_ASSERT_EQUAL_CHAR('7', t9Digit('S'));
  TEST_ASSERT_EQUAL_CHAR('9', t9Digit('z'));
  TEST_ASSERT_EQUAL_CHAR('5', t9Digit('5'));
  TEST_ASSERT_TRUE(t9Matches("Anna Smith", nullptr, "7648"));
  TEST_ASSERT_TRUE(t9Matches("Anna Smith", nullptr, "266"));
  TEST_ASSERT_FALSE(t9Matches("Anna Smith", nullptr, "9"));
  TEST_ASSERT_TRUE(t9Matches("Bob", "+355 69 123", "6912"));
  TEST_ASSERT_FALSE(t9Matches("Bob", "+355 69 123", ""));
}

// ---------------------------------------------------------------- calendar and DST
static int64_t utc(int y, int m, int d, int h, int mi) { return daysFromCivil(y, m, d) * 86400 + h * 3600 + mi * 60; }

void test_calendar() {
  TEST_ASSERT_EQUAL_INT64(0, daysFromCivil(1970, 1, 1));
  TEST_ASSERT_EQUAL_INT64(10957, daysFromCivil(2000, 1, 1));
  CivilDate c = civilFromDays(19723);
  TEST_ASSERT_EQUAL(2024, c.year);
  TEST_ASSERT_EQUAL(1, c.month);
  TEST_ASSERT_EQUAL(1, c.day);
  TEST_ASSERT_EQUAL(3, weekdayFromDays(0));                          // Thursday
  TEST_ASSERT_EQUAL(4, weekdayFromDays(daysFromCivil(2026, 12, 4))); // Friday
  TEST_ASSERT_EQUAL(29, daysInMonth(2024, 2));
  TEST_ASSERT_EQUAL(28, daysInMonth(2023, 2));
  TEST_ASSERT_EQUAL(28, daysInMonth(1900, 2));
  TEST_ASSERT_EQUAL(29, daysInMonth(2000, 2));
  TEST_ASSERT_EQUAL(29, nthWeekdayOfMonth(2026, 3, 6, -1));
  TEST_ASSERT_EQUAL(8, nthWeekdayOfMonth(2026, 3, 6, 2));
  for (int64_t d = -1000; d < 100000; d += 37) {
    CivilDate x = civilFromDays(d);
    TEST_ASSERT_EQUAL_INT64(d, daysFromCivil(x.year, x.month, x.day));
  }
}

void test_dst_eu() {
  // 2026: last Sunday of March (29th) 01:00 UTC -> last Sunday of October (25th) 01:00 UTC
  TEST_ASSERT_FALSE(dstActive(DstRule::EU, utc(2026, 3, 29, 0, 59), 60));
  TEST_ASSERT_TRUE(dstActive(DstRule::EU, utc(2026, 3, 29, 1, 0), 60));
  TEST_ASSERT_TRUE(dstActive(DstRule::EU, utc(2026, 10, 25, 0, 59), 60));
  TEST_ASSERT_FALSE(dstActive(DstRule::EU, utc(2026, 10, 25, 1, 0), 60));
  TEST_ASSERT_EQUAL(120, utcOffsetMinutes(DstRule::EU, 60, utc(2026, 7, 1, 12, 0)));
  TEST_ASSERT_EQUAL(60, utcOffsetMinutes(DstRule::EU, 60, utc(2026, 12, 1, 12, 0)));
  TEST_ASSERT_EQUAL(0, utcOffsetMinutes(DstRule::None, 0, utc(2026, 7, 1, 12, 0)));
}

void test_dst_us() {
  // New York 2026: 8 March 02:00 EST (07:00 UTC) -> 1 November 02:00 EDT (06:00 UTC)
  TEST_ASSERT_FALSE(dstActive(DstRule::US, utc(2026, 3, 8, 6, 59), -300));
  TEST_ASSERT_TRUE(dstActive(DstRule::US, utc(2026, 3, 8, 7, 0), -300));
  TEST_ASSERT_TRUE(dstActive(DstRule::US, utc(2026, 11, 1, 5, 59), -300));
  TEST_ASSERT_FALSE(dstActive(DstRule::US, utc(2026, 11, 1, 6, 0), -300));
  TEST_ASSERT_EQUAL(-240, utcOffsetMinutes(DstRule::US, -300, utc(2026, 7, 4, 12, 0)));
}

// ---------------------------------------------------------------- geodesy
void test_haversine() {
  TEST_ASSERT_DOUBLE_WITHIN(1.5, 343.5, haversineKm(51.5074, -0.1278, 48.8566, 2.3522)); // London - Paris
  TEST_ASSERT_DOUBLE_WITHIN(5.0, 3935.7, haversineKm(40.7128, -74.0060, 34.0522, -118.2437)); // NY - LA
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, haversineKm(10, 20, 10, 20));
  TEST_ASSERT_DOUBLE_WITHIN(1.0, M_PI * kEarthRadiusKm, haversineKm(0, 0, 0, 180));
  double brg = initialBearingDeg(51.5074, -0.1278, 48.8566, 2.3522);
  TEST_ASSERT_DOUBLE_WITHIN(2.0, 148.0, brg);
  TEST_ASSERT_EQUAL_STRING("N", compassPoint16(0));
  TEST_ASSERT_EQUAL_STRING("NNE", compassPoint16(22.5));
  TEST_ASSERT_EQUAL_STRING("E", compassPoint16(90));
  TEST_ASSERT_EQUAL_STRING("N", compassPoint16(359));
}

void test_mercator_and_cities() {
  double x, y, lat, lon;
  mercatorProject(0, 0, x, y);
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.5, x);
  TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.5, y);
  mercatorProject(41.33, 19.82, x, y);
  mercatorUnproject(x, y, lat, lon);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 41.33, lat);
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 19.82, lon);
  TEST_ASSERT_TRUE(mapCityCount() >= 100);
  for (int i = 0; i < mapCityCount(); ++i) {
    const MapCity &c = mapCity(i);
    TEST_ASSERT_TRUE(c.lat >= -90 && c.lat <= 90 && c.lon >= -180 && c.lon <= 180);
  }
}

// ---------------------------------------------------------------- passwords and RNG
static uint32_t lcg(void *ctx) {
  uint32_t &s = *static_cast<uint32_t *>(ctx);
  s = s * 1664525u + 1013904223u;
  return s;
}

void test_password_entropy() {
  TEST_ASSERT_DOUBLE_WITHIN(0.01, 78.66, passwordEntropyBits(12, 94));
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, passwordEntropyBits(0, 94));
  TEST_ASSERT_EQUAL(0, passwordStrengthLevel(20));
  TEST_ASSERT_EQUAL(3, passwordStrengthLevel(128));
  char pool[128];
  TEST_ASSERT_EQUAL(26u, buildCharPool(true, false, false, false, false, pool, sizeof(pool)));
  size_t all = buildCharPool(true, true, true, true, false, pool, sizeof(pool));
  size_t excl = buildCharPool(true, true, true, true, true, pool, sizeof(pool));
  TEST_ASSERT_EQUAL(all - 5, excl);
  TEST_ASSERT_NULL(strpbrk(pool, "0O1lI"));
  uint32_t st = 1;
  for (int i = 0; i < 2000; ++i) {
    TEST_ASSERT_TRUE(uniformBelow(lcg, &st, 7) < 7);
    int32_t v = uniformRange(lcg, &st, -3, 3);
    TEST_ASSERT_TRUE(v >= -3 && v <= 3);
  }
}

// ---------------------------------------------------------------- money
void test_cents() {
  int64_t c = 0;
  TEST_ASSERT_TRUE(parseCents("12", c));
  TEST_ASSERT_EQUAL_INT64(1200, c);
  TEST_ASSERT_TRUE(parseCents("12.5", c));
  TEST_ASSERT_EQUAL_INT64(1250, c);
  TEST_ASSERT_TRUE(parseCents("-3.07", c));
  TEST_ASSERT_EQUAL_INT64(-307, c);
  TEST_ASSERT_TRUE(parseCents("1,234.50", c));
  TEST_ASSERT_EQUAL_INT64(123450, c);
  TEST_ASSERT_FALSE(parseCents("abc", c));
  char b[32];
  formatCents(123450, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("1,234.50", b);
  formatCents(-307, b, sizeof(b));
  TEST_ASSERT_EQUAL_STRING("-3.07", b);
  formatCents(123456789, b, sizeof(b), false);
  TEST_ASSERT_EQUAL_STRING("1234567.89", b);
  TEST_ASSERT_EQUAL_INT64(1500, percentOfCents(10000, 1500));
  TEST_ASSERT_EQUAL_INT64(50, percentOfCents(333, 1500));   // 49.95 -> 50
  TEST_ASSERT_EQUAL_INT64(-50, percentOfCents(-333, 1500)); // half away from zero
  TEST_ASSERT_EQUAL_INT64(1800000000000LL, percentOfCents(10000000000000LL, 1800));
}

// ---------------------------------------------------------------- habits
void test_habit_streaks() {
  TEST_ASSERT_EQUAL(3, habitCurrentStreak(0b0111));
  TEST_ASSERT_EQUAL(2, habitCurrentStreak(0b0110)); // today not done yet: yesterday's streak counts
  TEST_ASSERT_EQUAL(0, habitCurrentStreak(0b0100));
  TEST_ASSERT_EQUAL(0, habitCurrentStreak(0));
  TEST_ASSERT_EQUAL(4, habitBestStreak(0b1111001101));
  TEST_ASSERT_EQUAL(64, habitBestStreak(~0ULL));
  TEST_ASSERT_EQUAL_HEX64(0b0110ULL, habitShiftDays(0b0011, 1));
}

// ---------------------------------------------------------------- mu-law
void test_mulaw_roundtrip() {
  for (int x = -32768; x <= 32767; x += 97) {
    int16_t d = mulawDecode(mulawEncode((int16_t)x));
    int err = d - x;
    if (err < 0) err = -err;
    int ax = x < 0 ? -x : x;
    TEST_ASSERT_TRUE_MESSAGE(err <= ax / 16 + 64, "mu-law error too large");
  }
  TEST_ASSERT_EQUAL_INT16(-mulawDecode(mulawEncode(1000)), mulawDecode(mulawEncode(-1000)));
  int16_t z = mulawDecode(mulawEncode(0));
  TEST_ASSERT_TRUE(z >= -8 && z <= 8);
  for (int u = 0; u < 256; ++u) {
    uint8_t enc = mulawEncode(mulawDecode((uint8_t)u));
    TEST_ASSERT_EQUAL_INT16(mulawDecode((uint8_t)u), mulawDecode(enc));
  }
}

// ---------------------------------------------------------------- HTML to text
struct LinkCollect {
  int count;
  char first[64];
};

static bool addLink(void *ctx, int index, const char *href) {
  LinkCollect *lc = static_cast<LinkCollect *>(ctx);
  if (index == 1) strncpy(lc->first, href, sizeof(lc->first) - 1);
  ++lc->count;
  return true;
}

void test_html_to_text() {
  const char *html = "<html><head><title>T</title><style>p{color:red}</style></head><body>"
                     "<nav>menu items</nav><h1>Big Title</h1><p>Hello &amp; welcome &lt;friend&gt;</p>"
                     "<script>var secret = 1;</script><ul><li>one</li><li>two</li></ul>"
                     "<p>See <a href=\"https://example.org/a\">the page</a>.</p></body></html>";
  char out[512];
  LinkCollect lc = {0, {0}};
  HtmlLinkSink sink = {addLink, &lc};
  size_t n = htmlToText(html, strlen(html), out, sizeof(out), &sink);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(out, "Hello & welcome <friend>"));
  TEST_ASSERT_NOT_NULL(strstr(out, "Big Title"));
  TEST_ASSERT_NOT_NULL(strchr(out, kHeadingMarker1));
  TEST_ASSERT_NULL(strstr(out, "secret"));
  TEST_ASSERT_NULL(strstr(out, "color:red"));
  TEST_ASSERT_NULL(strstr(out, "menu items"));
  TEST_ASSERT_NOT_NULL(strstr(out, "one"));
  TEST_ASSERT_NOT_NULL(strstr(out, "[1]"));
  TEST_ASSERT_EQUAL(1, lc.count);
  TEST_ASSERT_EQUAL_STRING("https://example.org/a", lc.first);
  char e[8];
  TEST_ASSERT_EQUAL(1u, decodeEntity("amp", 3, e));
  TEST_ASSERT_EQUAL_CHAR('&', e[0]);
}

struct ImgCollect {
  int count;
  char src[4][48];
  char alt[4][32];
  int link[4];
  int width[4];
};

static bool addImg(void *ctx, int index, const HtmlImage &im) {
  ImgCollect *ic = static_cast<ImgCollect *>(ctx);
  if (index < 1 || index > 4) return false;
  strncpy(ic->src[index - 1], im.src, sizeof(ic->src[0]) - 1);
  strncpy(ic->alt[index - 1], im.alt, sizeof(ic->alt[0]) - 1);
  ic->link[index - 1] = im.link;
  ic->width[index - 1] = im.width;
  ++ic->count;
  return true;
}

void test_html_rich() {
  const char *html = "<p>Intro <a href=\"/a\"><img src=\"/i/a.jpg?x=1&amp;y=2\" alt=\"Cat &amp; dog\" width=\"640\" "
                     "height=\"480\"></a></p>"
                     "<img src=\"data:image/gif;base64,R0\" data-src=\"/lazy.png\" width=\"50%\">"
                     "<img src=\"/pixel.gif\" width=\"1\" height=\"1\">"
                     "<blockquote><p>Quoted words</p></blockquote><hr>"
                     "<figure><img srcset=\"/s1.jpg 1x, /s2.jpg 2x\"><figcaption>A caption</figcaption></figure>"
                     "<h2><a href=\"/t\">Linked title</a></h2><p><a href=\"/e\"></a>After</p>";
  char out[512];
  LinkCollect lc = {0, {0}};
  HtmlLinkSink ls = {addLink, &lc};
  ImgCollect ic;
  memset(&ic, 0, sizeof(ic));
  HtmlImageSink is = {addImg, &ic};
  htmlToText(html, strlen(html), out, sizeof(out), &ls, &is);
  TEST_ASSERT_EQUAL(3, ic.count);
  TEST_ASSERT_EQUAL_STRING("/i/a.jpg?x=1&y=2", ic.src[0]);
  TEST_ASSERT_EQUAL_STRING("Cat & dog", ic.alt[0]);
  TEST_ASSERT_EQUAL(1, ic.link[0]);
  TEST_ASSERT_EQUAL(640, ic.width[0]);
  TEST_ASSERT_EQUAL_STRING("/lazy.png", ic.src[1]);
  TEST_ASSERT_EQUAL(0, ic.link[1]);
  TEST_ASSERT_EQUAL(0, ic.width[1]);
  TEST_ASSERT_EQUAL_STRING("/s1.jpg", ic.src[2]);
  TEST_ASSERT_EQUAL(3, lc.count);
  TEST_ASSERT_NULL(strstr(out, "[1]")); // the picture carries the link
  TEST_ASSERT_NULL(strstr(out, "[3]")); // empty anchor
  TEST_ASSERT_NOT_NULL(strstr(out, "Intro\n\n\x03" "1\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\n\x03" "2\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\x04Quoted words"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\n\x05\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\x06" "A caption"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\x01[2] Linked title"));
  TEST_ASSERT_NOT_NULL(strstr(out, "After"));
  // without an image sink no rich markers reach plain text
  char plain[512];
  htmlToText(html, strlen(html), plain, sizeof(plain), nullptr);
  for (const char *c = plain; *c; ++c) TEST_ASSERT_FALSE(*c >= kImageMarker && *c <= kCaptionMarker);
  TEST_ASSERT_NOT_NULL(strstr(plain, "Quoted words"));
}

struct FormCollect {
  int forms = 0;
  char action[4][64];
  bool post[4];
  int fields = 0;
  int form[16];
  HtmlFieldKind kind[16];
  char name[16][32];
  char value[16][32];
  char hint[16][32];
};
static bool addForm(void *ctx, int index, const char *action, bool post) {
  auto *fc = static_cast<FormCollect *>(ctx);
  if (index > 4) return false;
  strncpy(fc->action[index - 1], action, 63);
  fc->action[index - 1][63] = 0;
  fc->post[index - 1] = post;
  fc->forms = index;
  return true;
}
static bool addField(void *ctx, int index, const HtmlField &f) {
  auto *fc = static_cast<FormCollect *>(ctx);
  if (index > 16) return false;
  int i = index - 1;
  fc->form[i] = f.form;
  fc->kind[i] = f.kind;
  strncpy(fc->name[i], f.name, 31);
  fc->name[i][31] = 0;
  strncpy(fc->value[i], f.value, 31);
  fc->value[i][31] = 0;
  strncpy(fc->hint[i], f.hint, 31);
  fc->hint[i][31] = 0;
  fc->fields = index;
  return true;
}

void test_html_tables_and_forms() {
  const char *html =
      "<table><tr><th>City</th><th>Temp</th></tr>"
      "<tr><td>Oslo</td><td><p>4 C</p></td></tr>"
      "<tr><td><a href=\"/r\">Rome</a></td><td>18 C<br>sunny</td></tr></table>"
      "<form action=\"/search?old=1#x\" method=\"get\"><input type=\"search\" name=\"q\" placeholder=\"Search "
      "&amp; find\"><input type=\"hidden\" name=\"lang\" value=\"en\"><input type=\"checkbox\" name=\"safe\" checked>"
      "<input type=\"checkbox\" name=\"off\"><select name=\"n\"><option value=\"10\">10</option><option "
      "selected>20</option></select><button type=\"submit\" name=\"go\" value=\"1\">Search now</button>"
      "<input type=\"password\" name=\"pw\"></form>"
      "<form method=\"POST\" action=\"/login\"><input name=\"user\"><textarea name=\"msg\">hi</textarea></form>"
      "<p>End</p>";
  char out[1024];
  ImgCollect ic;
  memset(&ic, 0, sizeof(ic));
  HtmlImageSink is = {addImg, &ic};
  LinkCollect lc = {0, {0}};
  HtmlLinkSink ls = {addLink, &lc};
  FormCollect fc;
  HtmlFormSink fs = {addForm, addField, &fc};
  htmlToText(html, strlen(html), out, sizeof(out), &ls, &is, &fs);
  TEST_ASSERT_NOT_NULL(strstr(out, "\x08" "City\x1F" "Temp\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\x07" "Oslo\x1F" "4 C\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "\x07[1] Rome\x1F" "18 C sunny\n"));
  // side-by-side boxes don't run together; text split by inline tags still joins
  const char *boxes = "<div><span>PIZZA</span><span>POGRADEC</span><a href=\"#m\">Menu</a><a href=\"/r\">Book</a>"
                      "<strong>48</strong><span>hours</span> and <b>bold</b>ly</div>";
  char small[160];
  htmlToText(boxes, strlen(boxes), small, sizeof(small), nullptr);
  TEST_ASSERT_EQUAL_STRING("PIZZA POGRADEC Menu [1] Book 48 hours and boldly", small);
  const char *icons = "<p>Oven</p><p>\xEE\x80\x81 \xEF\xA3\xBF</p><ul><li>a<ul><li>b</li></ul></li></ul>";
  htmlToText(icons, strlen(icons), small, sizeof(small), nullptr);
  TEST_ASSERT_NULL(strstr(small, "\n \n"));
  TEST_ASSERT_NOT_NULL(strstr(small, "Oven\n\n"));
  // forms
  TEST_ASSERT_EQUAL(2, fc.forms);
  TEST_ASSERT_EQUAL_STRING("/search?old=1#x", fc.action[0]);
  TEST_ASSERT_FALSE(fc.post[0]);
  TEST_ASSERT_TRUE(fc.post[1]);
  TEST_ASSERT_EQUAL(7, fc.fields);
  TEST_ASSERT_EQUAL_STRING("q", fc.name[0]);
  TEST_ASSERT_TRUE(fc.kind[0] == HtmlFieldKind::Text);
  TEST_ASSERT_EQUAL_STRING("Search & find", fc.hint[0]);
  TEST_ASSERT_EQUAL_STRING("lang", fc.name[1]);
  TEST_ASSERT_TRUE(fc.kind[1] == HtmlFieldKind::Hidden);
  TEST_ASSERT_EQUAL_STRING("safe", fc.name[2]);
  TEST_ASSERT_EQUAL_STRING("on", fc.value[2]);
  TEST_ASSERT_EQUAL_STRING("n", fc.name[3]);
  TEST_ASSERT_EQUAL_STRING("20", fc.value[3]);
  TEST_ASSERT_EQUAL_STRING("go", fc.name[4]);
  TEST_ASSERT_TRUE(fc.kind[4] == HtmlFieldKind::Submit);
  TEST_ASSERT_EQUAL(2, fc.form[5]); // POST form: reported ...
  TEST_ASSERT_EQUAL_STRING("user", fc.name[5]);
  TEST_ASSERT_EQUAL_STRING("msg", fc.name[6]);
  TEST_ASSERT_NOT_NULL(strstr(out, "\n\x1E" "1\n"));
  TEST_ASSERT_NULL(strstr(out, "\x1E" "6")); // ... but not shown
  TEST_ASSERT_NULL(strstr(out, "\x1E" "7"));
  TEST_ASSERT_NULL(strstr(out, "Search now"));
  TEST_ASSERT_NULL(strstr(out, "hi\n"));
  TEST_ASSERT_NOT_NULL(strstr(out, "End"));
  // without the forms sink a form stays hidden, as before
  htmlToText(html, strlen(html), out, sizeof(out), nullptr, &is);
  TEST_ASSERT_NULL(strchr(out, '\x1E'));
  // plain mode keeps the old table text
  htmlToText(html, strlen(html), out, sizeof(out), nullptr);
  TEST_ASSERT_NULL(strchr(out, '\x07'));
  TEST_ASSERT_NOT_NULL(strstr(out, "Oslo"));

  char url[128];
  const char *names[] = {"q", "lang", "", "x"};
  const char *vals[] = {"caf\xC3\xA9 & bar/1", "en", "skip", nullptr};
  TEST_ASSERT_TRUE(formGetUrl("https://s.example/find?a=1#top", names, vals, 4, url, sizeof(url)));
  TEST_ASSERT_EQUAL_STRING("https://s.example/find?q=caf%C3%A9+%26+bar%2F1&lang=en&x=", url);
  TEST_ASSERT_TRUE(formGetUrl("https://s.example/", names, vals, 0, url, sizeof(url)));
  TEST_ASSERT_EQUAL_STRING("https://s.example/", url);
  TEST_ASSERT_FALSE(formGetUrl("https://s.example/find", names, vals, 4, url, 30));
}

// ---------------------------------------------------------------- text helpers, hashing, weather
void test_text_and_hash() {
  char out[64];
  sanitizeText("Caf\xC3\xA9 25\xC2\xB0", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Cafe 25\xC2\xB0", out);
  // decoration is dropped, middle dots become bullets, other scripts stay visible as '?'
  sanitizeText("Pizza \xC2\xB7 Pogradec \xE2\x86\x97 \xE2\x97\x8E\xEF\xB8\x8F\xF0\x9F\x8D\x95 e\xCC\x81 \xD0\x96", out,
               sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Pizza \xE2\x80\xA2 Pogradec   e ?", out);
  TEST_ASSERT_EQUAL_HEX32(0x811C9DC5u, fnv1a32(""));
  TEST_ASSERT_EQUAL_HEX32(0xE40C292Cu, fnv1a32("a"));
  char h[9];
  fnvHex8("a", h);
  TEST_ASSERT_EQUAL(8u, strlen(h));

  static char buf[2000];
  buf[0] = 0;
  for (int i = 0; i < 100; ++i) strcat(buf, "word ");
  size_t len = strlen(buf);
  size_t brk = nextPageBreak(buf, len, 20, 2);
  TEST_ASSERT_TRUE(brk > 0 && brk <= 42);
  TEST_ASSERT_TRUE(buf[brk - 1] == ' ' || buf[brk] == ' ');
  size_t pos = 0;
  int pages = 0;
  while (pos < len && pages < 1000) {
    size_t nb = nextPageBreak(buf + pos, len - pos, 20, 2);
    TEST_ASSERT_TRUE(nb > 0);
    pos += nb;
    ++pages;
  }
  TEST_ASSERT_EQUAL(len, pos);

  TEST_ASSERT_EQUAL(WeatherGroup::Clear, weatherGroup(0));
  TEST_ASSERT_EQUAL(WeatherGroup::PartlyCloudy, weatherGroup(2));
  TEST_ASSERT_EQUAL(WeatherGroup::Fog, weatherGroup(45));
  TEST_ASSERT_EQUAL(WeatherGroup::Drizzle, weatherGroup(53));
  TEST_ASSERT_EQUAL(WeatherGroup::Rain, weatherGroup(63));
  TEST_ASSERT_EQUAL(WeatherGroup::Snow, weatherGroup(75));
  TEST_ASSERT_EQUAL(WeatherGroup::Showers, weatherGroup(81));
  TEST_ASSERT_EQUAL(WeatherGroup::Thunder, weatherGroup(95));
}

void runVoipTests(); // test_voip.cpp
void runWeatherTests(); // test_weather.cpp
void runMediaTests(); // test_media.cpp
void runJpegTests(); // test_jpeg.cpp
void runCamTests(); // test_cam.cpp
void runQrTests(); // test_qr.cpp
void runBatteryTests(); // test_battery.cpp
void runAviTests(); // test_avi.cpp
void runPixelTests(); // test_pixels.cpp
void runSpectrumTests(); // test_spectrum.cpp
void runLrcTests(); // test_lrc.cpp
void runRadioTests(); // test_radio.cpp
void runMp4Tests(); // test_mp4.cpp
void runId3WriteTests(); // test_id3write.cpp
void runMusicScanTests(); // test_musicscan.cpp
void runThumbCacheTests(); // test_thumbcache.cpp

static int runAll() {
  UNITY_BEGIN();
  RUN_TEST(test_expr_precedence);
  RUN_TEST(test_expr_functions_degrees);
  RUN_TEST(test_expr_errors);
  RUN_TEST(test_format_number);
  RUN_TEST(test_units_temperature);
  RUN_TEST(test_units_other);
  RUN_TEST(test_morse_roundtrip);
  RUN_TEST(test_base_conversion);
  RUN_TEST(test_bit_ops);
  RUN_TEST(test_2048_slide_row);
  RUN_TEST(test_2048_board);
  RUN_TEST(test_metrorun_collisions);
  RUN_TEST(test_metrorun_deterministic);
  RUN_TEST(test_t9);
  RUN_TEST(test_calendar);
  RUN_TEST(test_dst_eu);
  RUN_TEST(test_dst_us);
  RUN_TEST(test_haversine);
  RUN_TEST(test_mercator_and_cities);
  RUN_TEST(test_password_entropy);
  RUN_TEST(test_cents);
  RUN_TEST(test_habit_streaks);
  RUN_TEST(test_mulaw_roundtrip);
  RUN_TEST(test_html_to_text);
  RUN_TEST(test_html_rich);
  RUN_TEST(test_html_tables_and_forms);
  RUN_TEST(test_text_and_hash);
  runVoipTests();
  runWeatherTests();
  runMediaTests();
  runJpegTests();
  runCamTests();
  runQrTests();
  runBatteryTests();
  runAviTests();
  runPixelTests();
  runSpectrumTests();
  runLrcTests();
  runRadioTests();
  runMp4Tests();
  runId3WriteTests();
  runMusicScanTests();
  runThumbCacheTests();
  return UNITY_END();
}

#ifdef ARDUINO
#include <Arduino.h>
void setup() {
  delay(2000); // let the USB CDC host attach
  runAll();
}
void loop() {}
#else
int main() { return runAll(); }
#endif
