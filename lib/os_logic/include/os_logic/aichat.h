// Pure request/response helpers for the AI Assistant cloud chatbot (Google
// Gemini and NVIDIA NIM). Pure C++17 with no Arduino/LVGL dependencies so it
// is unit-tested on the host.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {
namespace aichat {

enum class Provider : uint8_t {
  Google = 0, // Google Gemini REST API (generativelanguage.googleapis.com)
  Nvidia = 1, // NVIDIA NIM OpenAI-compatible API (integrate.api.nvidia.com)
};

struct Turn {
  bool user;
  const char *text;
};

struct Attachment {
  const char *mimeType; // "image/jpeg" / "image/png" for images; nullptr for plain text file
  const char *name;     // filename label for text files
  const uint8_t *data;  // raw file bytes (binary for image, UTF-8 for text)
  size_t len;
};

constexpr const char *kDefaultGoogleModel = "gemini-2.5-flash";
constexpr const char *kDefaultNvidiaModel = "meta/llama-3.1-8b-instruct";

// Build the HTTPS endpoint URL for the chosen provider and model.
// Returns false if the buffer is too small or model is invalid.
bool buildUrl(Provider provider, const char *model, char *out, size_t cap);

// Build the HTTP authentication header name and value.
// Google uses "x-goog-api-key: <key>", NVIDIA uses "Authorization: Bearer <key>".
bool buildAuthHeader(Provider provider, const char *apiKey, char *nameOut, size_t nameCap, char *valOut,
                     size_t valCap);

// Build the JSON POST body containing the system prompt, conversation turns,
// and an optional photo or text-file attachment on the final user turn.
// Returns bytes written (excluding NUL), or 0 if cap is too small / invalid.
size_t buildRequestBody(Provider provider, const char *model, const Turn *turns, int count, char *out, size_t cap,
                        const Attachment *attach = nullptr);

// Extract the assistant's reply text from a Google Gemini or NVIDIA NIM JSON
// response. On API error payloads, writes the error message to errOut (if
// provided) and returns false.
bool extractReply(Provider provider, const char *json, size_t len, char *out, size_t cap, char *errOut = nullptr,
                  size_t errCap = 0);

// Build the HTTPS endpoint URL for listing all models available to the API key.
bool buildModelsUrl(Provider provider, char *out, size_t cap);

// Extract model IDs from the provider's /models JSON response.
// Google: strips "models/" and keeps entries supporting generateContent.
// NVIDIA: reads data[].id. Returns number of models written (0..maxModels).
int extractModels(Provider provider, const char *json, size_t len, char (*out)[80], int maxModels);

// Strip basic markdown formatting and map common UTF-8 punctuation to glyphs
// supported by LVGL's built-in Montserrat font (ASCII + degree + bullet).
size_t sanitizeForDisplay(const char *in, char *out, size_t cap);

} // namespace aichat
} // namespace oslogic
