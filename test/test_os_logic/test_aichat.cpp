#include <string.h>
#include <unity.h>

#include "os_logic/aichat.h"

using namespace oslogic::aichat;

static void test_aichat_urls_and_auth() {
  char url[220];
  TEST_ASSERT_TRUE(buildUrl(Provider::Google, "gemini-2.5-flash", url, sizeof(url)));
  TEST_ASSERT_EQUAL_STRING("https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent",
                           url);
  TEST_ASSERT_FALSE(buildUrl(Provider::Google, "bad model!", url, sizeof(url)));

  TEST_ASSERT_TRUE(buildUrl(Provider::Nvidia, "meta/llama-3.1-8b-instruct", url, sizeof(url)));
  TEST_ASSERT_EQUAL_STRING("https://integrate.api.nvidia.com/v1/chat/completions", url);

  char hn[32], hv[128];
  TEST_ASSERT_TRUE(buildAuthHeader(Provider::Google, "AIzaTest123", hn, sizeof(hn), hv, sizeof(hv)));
  TEST_ASSERT_EQUAL_STRING("x-goog-api-key", hn);
  TEST_ASSERT_EQUAL_STRING("AIzaTest123", hv);

  TEST_ASSERT_TRUE(buildAuthHeader(Provider::Nvidia, "nvapi-xyz", hn, sizeof(hn), hv, sizeof(hv)));
  TEST_ASSERT_EQUAL_STRING("Authorization", hn);
  TEST_ASSERT_EQUAL_STRING("Bearer nvapi-xyz", hv);

  TEST_ASSERT_FALSE(buildAuthHeader(Provider::Google, "", hn, sizeof(hn), hv, sizeof(hv)));
}

static void test_aichat_request_bodies() {
  Turn turns[] = {
      {true, "Hi \"world\"\nline2"},
      {false, "Hello!"},
      {true, "2+2?"},
  };
  char body[2048];
  size_t n = buildRequestBody(Provider::Google, "gemini-2.5-flash", turns, 3, body, sizeof(body));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(body, "\"systemInstruction\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"role\":\"user\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"role\":\"model\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "Hi \\\"world\\\"\\nline2"));

  n = buildRequestBody(Provider::Nvidia, "meta/llama-3.1-8b-instruct", turns, 3, body, sizeof(body));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(body, "\"model\":\"meta/llama-3.1-8b-instruct\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"role\":\"system\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"role\":\"assistant\""));
  TEST_ASSERT_NOT_NULL(strstr(body, "\"max_tokens\":512"));

  // Overflow returns 0
  char tiny[40];
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)buildRequestBody(Provider::Google, "gemini-2.5-flash", turns, 3, tiny, sizeof(tiny)));
}

static void test_aichat_extract_google() {
  const char *resp =
      "{\"candidates\":[{\"content\":{\"parts\":[{\"thought\":true,\"text\":\"internal\"},"
      "{\"text\":\"Hello from Gemini!\\nLine \\\"2\\\"\"}],\"role\":\"model\"}}]}";
  char out[256], err[128];
  TEST_ASSERT_TRUE(extractReply(Provider::Google, resp, strlen(resp), out, sizeof(out), err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("Hello from Gemini!\nLine \"2\"", out);
  TEST_ASSERT_EQUAL_STRING("", err);

  const char *errResp = "{\"error\":{\"code\":400,\"message\":\"API key not valid.\"}}";
  TEST_ASSERT_FALSE(extractReply(Provider::Google, errResp, strlen(errResp), out, sizeof(out), err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("API key not valid.", err);
}

static void test_aichat_extract_nvidia() {
  const char *resp =
      "{\"id\":\"cmpl-1\",\"choices\":[{\"index\":0,\"message\":{\"role\":\"assistant\","
      "\"content\":\"4 is the answer.\\n\\u2019quoted\\u2019\"}}]}";
  char out[256], err[128];
  TEST_ASSERT_TRUE(extractReply(Provider::Nvidia, resp, strlen(resp), out, sizeof(out), err, sizeof(err)));
  TEST_ASSERT_NOT_NULL(strstr(out, "4 is the answer."));

  const char *errResp = "{\"detail\":\"Invalid API key\"}";
  TEST_ASSERT_FALSE(extractReply(Provider::Nvidia, errResp, strlen(errResp), out, sizeof(out), err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("Invalid API key", err);
}

static void test_aichat_sanitize() {
  char out[256];
  sanitizeForDisplay("### Title\n**Bold** and `code`\n- Item 1\nIt\xE2\x80\x99s 22\xC2\xB0" "C \xE2\x80\x94 great\xE2\x80\xA6  \n",
                     out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Title\nBold and code\n\xE2\x80\xA2 Item 1\nIt's 22\xC2\xB0" "C - great...", out);
}

static void test_aichat_models_list() {
  char url[128];
  TEST_ASSERT_TRUE(buildModelsUrl(Provider::Google, url, sizeof(url)));
  TEST_ASSERT_NOT_NULL(strstr(url, "generativelanguage.googleapis.com/v1beta/models"));
  TEST_ASSERT_TRUE(buildModelsUrl(Provider::Nvidia, url, sizeof(url)));
  TEST_ASSERT_EQUAL_STRING("https://integrate.api.nvidia.com/v1/models", url);

  const char *gJson =
      "{\"models\":["
      "{\"name\":\"models/embedding-001\",\"supportedGenerationMethods\":[\"embedContent\"]},"
      "{\"name\":\"models/gemini-2.5-flash\",\"supportedGenerationMethods\":[\"generateContent\",\"countTokens\"]},"
      "{\"name\":\"models/gemini-2.5-pro\",\"supportedGenerationMethods\":[\"generateContent\"]}"
      "]}";
  char mods[8][80];
  int n = extractModels(Provider::Google, gJson, strlen(gJson), mods, 8);
  TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL_STRING("gemini-2.5-flash", mods[0]);
  TEST_ASSERT_EQUAL_STRING("gemini-2.5-pro", mods[1]);

  const char *nJson =
      "{\"object\":\"list\",\"data\":["
      "{\"id\":\"meta/llama-3.3-70b-instruct\",\"object\":\"model\"},"
      "{\"id\":\"deepseek-ai/deepseek-r1\",\"object\":\"model\"}"
      "]}";
  n = extractModels(Provider::Nvidia, nJson, strlen(nJson), mods, 8);
  TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL_STRING("meta/llama-3.3-70b-instruct", mods[0]);
  TEST_ASSERT_EQUAL_STRING("deepseek-ai/deepseek-r1", mods[1]);
}

static void test_aichat_attachments() {
  Turn turns[1] = {{true, "What is in this?"}};
  const uint8_t imgBytes[3] = {'A', 'B', 'C'}; // base64 -> "QUJD"
  Attachment img{"image/jpeg", "pic.jpg", imgBytes, sizeof(imgBytes)};
  char body[1024];

  size_t n = buildRequestBody(Provider::Google, "gemini-2.5-flash", turns, 1, body, sizeof(body), &img);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(body, "\"inline_data\":{\"mime_type\":\"image/jpeg\",\"data\":\"QUJD\"}"));

  n = buildRequestBody(Provider::Nvidia, "meta/llama-3.2-11b-vision-instruct", turns, 1, body, sizeof(body), &img);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(body, "\"image_url\":{\"url\":\"data:image/jpeg;base64,QUJD\"}"));

  const char *txt = "line1\nline2";
  Attachment file{nullptr, "notes.txt", reinterpret_cast<const uint8_t *>(txt), strlen(txt)};
  n = buildRequestBody(Provider::Google, "gemini-2.5-flash", turns, 1, body, sizeof(body), &file);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NOT_NULL(strstr(body, "[Attached file: notes.txt]\\nline1\\nline2\\n\\nWhat is in this?"));
}

void runAiChatTests() {
  RUN_TEST(test_aichat_urls_and_auth);
  RUN_TEST(test_aichat_request_bodies);
  RUN_TEST(test_aichat_extract_google);
  RUN_TEST(test_aichat_extract_nvidia);
  RUN_TEST(test_aichat_sanitize);
  RUN_TEST(test_aichat_models_list);
  RUN_TEST(test_aichat_attachments);
}
