#include "os_logic/aichat.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {
namespace aichat {

namespace {
constexpr const char *kSystemPrompt =
    "You are AI Assistant on PocketlumeOS, a 320x480 pocket device. "
    "Be helpful and concise. Reply in plain text without markdown.";

struct Buf {
  char *p;
  size_t cap;
  size_t n;
  bool overflow;

  void put(char c) {
    if (n + 1 < cap) p[n++] = c;
    else overflow = true;
  }

  void puts(const char *s) {
    if (!s) return;
    while (*s) put(*s++);
  }

  void putJsonStrRaw(const char *s, size_t len) {
    if (!s) return;
    for (size_t i = 0; i < len; ++i) {
      unsigned char c = static_cast<unsigned char>(s[i]);
      if (c == '"') puts("\\\"");
      else if (c == '\\') puts("\\\\");
      else if (c == '\n') puts("\\n");
      else if (c == '\r') puts("\\r");
      else if (c == '\t') puts("\\t");
      else if (c < 0x20) {
        char esc[7];
        snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
        puts(esc);
      } else {
        put((char)c);
      }
    }
  }

  void putJsonStr(const char *s) {
    put('"');
    if (s) putJsonStrRaw(s, strlen(s));
    put('"');
  }

  void putBase64(const uint8_t *data, size_t len) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0;
    while (i + 3 <= len) {
      uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | (uint32_t)data[i + 2];
      put(kB64[(v >> 18) & 0x3F]);
      put(kB64[(v >> 12) & 0x3F]);
      put(kB64[(v >> 6) & 0x3F]);
      put(kB64[v & 0x3F]);
      i += 3;
    }
    if (i < len) {
      uint32_t v = (uint32_t)data[i] << 16;
      if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
      put(kB64[(v >> 18) & 0x3F]);
      put(kB64[(v >> 12) & 0x3F]);
      put(i + 1 < len ? kB64[(v >> 6) & 0x3F] : '=');
      put('=');
    }
  }
};

bool validModel(const char *m) {
  if (!m || !m[0]) return false;
  for (const char *p = m; *p; ++p) {
    char c = *p;
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
              c == '.' || c == '/' || c == ':';
    if (!ok) return false;
  }
  return true;
}

// ------------------------------------------------------------------ minimal JSON scanner
struct JsonCur {
  const char *s;
  size_t len;
  size_t i;

  void skipWs() {
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
  }

  bool eof() const { return i >= len; }
  char peek() const { return i < len ? s[i] : '\0'; }
};

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void emitCodepoint(uint32_t cp, char *out, size_t cap, size_t &n) {
  auto push = [&](char c) {
    if (out && n + 1 < cap) out[n++] = c;
  };
  if (cp < 0x80) {
    push((char)cp);
  } else if (cp < 0x800) {
    push((char)(0xC0 | (cp >> 6)));
    push((char)(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    push((char)(0xE0 | (cp >> 12)));
    push((char)(0x80 | ((cp >> 6) & 0x3F)));
    push((char)(0x80 | (cp & 0x3F)));
  } else {
    push('?');
  }
}

// Reads a JSON string starting at '"'. Writes unescaped UTF-8 to out (if non-null).
bool readJsonString(JsonCur &c, char *out, size_t cap, size_t *outLen = nullptr) {
  c.skipWs();
  if (c.peek() != '"') return false;
  ++c.i;
  size_t n = 0;
  while (c.i < c.len) {
    char ch = c.s[c.i++];
    if (ch == '"') {
      if (out && cap) out[n < cap ? n : cap - 1] = '\0';
      if (outLen) *outLen = n;
      return true;
    }
    if (ch == '\\') {
      if (c.i >= c.len) return false;
      char e = c.s[c.i++];
      switch (e) {
      case '"':
      case '\\':
      case '/':
        if (out && n + 1 < cap) out[n++] = e;
        break;
      case 'b':
        if (out && n + 1 < cap) out[n++] = '\b';
        break;
      case 'f':
        if (out && n + 1 < cap) out[n++] = '\f';
        break;
      case 'n':
        if (out && n + 1 < cap) out[n++] = '\n';
        break;
      case 'r':
        if (out && n + 1 < cap) out[n++] = '\r';
        break;
      case 't':
        if (out && n + 1 < cap) out[n++] = '\t';
        break;
      case 'u': {
        if (c.i + 4 > c.len) return false;
        int h0 = hexVal(c.s[c.i]), h1 = hexVal(c.s[c.i + 1]), h2 = hexVal(c.s[c.i + 2]), h3 = hexVal(c.s[c.i + 3]);
        if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
        c.i += 4;
        uint32_t cp = (uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
        // Skip low surrogate if this is a UTF-16 surrogate pair
        if (cp >= 0xD800 && cp <= 0xDBFF && c.i + 6 <= c.len && c.s[c.i] == '\\' && c.s[c.i + 1] == 'u') {
          c.i += 6;
          if (out && n + 1 < cap) out[n++] = ' ';
        } else {
          emitCodepoint(cp, out, cap, n);
        }
        break;
      }
      default:
        if (out && n + 1 < cap) out[n++] = e;
        break;
      }
    } else {
      if (out && n + 1 < cap) out[n++] = ch;
    }
  }
  return false;
}

bool skipJsonValue(JsonCur &c, int depth = 0) {
  if (depth > 32) return false;
  c.skipWs();
  if (c.eof()) return false;
  char ch = c.peek();
  if (ch == '"') return readJsonString(c, nullptr, 0);
  if (ch == '{') {
    ++c.i;
    c.skipWs();
    if (c.peek() == '}') {
      ++c.i;
      return true;
    }
    for (;;) {
      if (!readJsonString(c, nullptr, 0)) return false;
      c.skipWs();
      if (c.peek() != ':') return false;
      ++c.i;
      if (!skipJsonValue(c, depth + 1)) return false;
      c.skipWs();
      if (c.peek() == ',') {
        ++c.i;
        continue;
      }
      if (c.peek() == '}') {
        ++c.i;
        return true;
      }
      return false;
    }
  }
  if (ch == '[') {
    ++c.i;
    c.skipWs();
    if (c.peek() == ']') {
      ++c.i;
      return true;
    }
    for (;;) {
      if (!skipJsonValue(c, depth + 1)) return false;
      c.skipWs();
      if (c.peek() == ',') {
        ++c.i;
        continue;
      }
      if (c.peek() == ']') {
        ++c.i;
        return true;
      }
      return false;
    }
  }
  // number, true, false, null
  size_t start = c.i;
  while (c.i < c.len) {
    char v = c.s[c.i];
    if (v == ',' || v == '}' || v == ']' || v == ' ' || v == '\t' || v == '\r' || v == '\n') break;
    ++c.i;
  }
  return c.i > start;
}

// Find a key inside the JSON object at c. Leaves c positioned at the value.
bool findKey(JsonCur &c, const char *target) {
  c.skipWs();
  if (c.peek() != '{') return false;
  ++c.i;
  c.skipWs();
  if (c.peek() == '}') return false;
  char key[64];
  for (;;) {
    size_t klen = 0;
    if (!readJsonString(c, key, sizeof(key), &klen)) return false;
    c.skipWs();
    if (c.peek() != ':') return false;
    ++c.i;
    c.skipWs();
    if (strcmp(key, target) == 0) return true;
    if (!skipJsonValue(c)) return false;
    c.skipWs();
    if (c.peek() == ',') {
      ++c.i;
      continue;
    }
    return false;
  }
}

// Step into the first element of the JSON array at c.
bool enterArrayFirst(JsonCur &c) {
  c.skipWs();
  if (c.peek() != '[') return false;
  ++c.i;
  c.skipWs();
  return !c.eof() && c.peek() != ']';
}

bool extractError(const char *json, size_t len, char *errOut, size_t errCap) {
  if (!errOut || errCap == 0) return false;
  errOut[0] = '\0';
  JsonCur c{json, len, 0};
  if (findKey(c, "error")) {
    c.skipWs();
    if (c.peek() == '{') {
      if (findKey(c, "message")) return readJsonString(c, errOut, errCap);
    } else if (c.peek() == '"') {
      return readJsonString(c, errOut, errCap);
    }
  }
  JsonCur c2{json, len, 0};
  if (findKey(c2, "detail")) return readJsonString(c2, errOut, errCap);
  JsonCur c3{json, len, 0};
  if (findKey(c3, "title")) return readJsonString(c3, errOut, errCap);
  return false;
}
} // namespace

bool buildUrl(Provider provider, const char *model, char *out, size_t cap) {
  if (!out || cap < 16) return false;
  if (provider == Provider::Nvidia) {
    const char *u = "https://integrate.api.nvidia.com/v1/chat/completions";
    if (strlen(u) + 1 > cap) return false;
    strcpy(out, u);
    return true;
  }
  const char *m = (model && model[0]) ? model : kDefaultGoogleModel;
  if (!validModel(m)) return false;
  int n = snprintf(out, cap, "https://generativelanguage.googleapis.com/v1beta/models/%s:generateContent", m);
  return n > 0 && (size_t)n < cap;
}

bool buildAuthHeader(Provider provider, const char *apiKey, char *nameOut, size_t nameCap, char *valOut,
                     size_t valCap) {
  if (!apiKey || !apiKey[0] || !nameOut || !valOut || nameCap < 2 || valCap < 2) return false;
  if (provider == Provider::Google) {
    int nn = snprintf(nameOut, nameCap, "x-goog-api-key");
    int vn = snprintf(valOut, valCap, "%s", apiKey);
    return nn > 0 && (size_t)nn < nameCap && vn > 0 && (size_t)vn < valCap;
  }
  int nn = snprintf(nameOut, nameCap, "Authorization");
  int vn = snprintf(valOut, valCap, "Bearer %s", apiKey);
  return nn > 0 && (size_t)nn < nameCap && vn > 0 && (size_t)vn < valCap;
}

size_t buildRequestBody(Provider provider, const char *model, const Turn *turns, int count, char *out, size_t cap,
                        const Attachment *attach) {
  if (!out || cap < 32 || !turns || count <= 0) return 0;
  Buf b{out, cap, 0, false};

  const bool hasAttach = attach && attach->data && attach->len > 0;
  const bool isImage = hasAttach && attach->mimeType && strncmp(attach->mimeType, "image/", 6) == 0;

  int lastUser = -1;
  for (int i = count - 1; i >= 0; --i) {
    if (turns[i].user && turns[i].text && turns[i].text[0]) {
      lastUser = i;
      break;
    }
  }

  auto emitTextWithOptionalFile = [&](const char *text, bool addTextFile) {
    b.put('"');
    if (addTextFile) {
      b.puts("[Attached file: ");
      b.putJsonStrRaw(attach->name && attach->name[0] ? attach->name : "file",
                      attach->name && attach->name[0] ? strlen(attach->name) : 4);
      b.puts("]\\n");
      b.putJsonStrRaw(reinterpret_cast<const char *>(attach->data), attach->len);
      b.puts("\\n\\n");
    }
    b.putJsonStrRaw(text, strlen(text));
    b.put('"');
  };

  if (provider == Provider::Google) {
    b.puts("{\"systemInstruction\":{\"parts\":[{\"text\":");
    b.putJsonStr(kSystemPrompt);
    b.puts("}]},\"contents\":[");
    bool first = true;
    for (int i = 0; i < count; ++i) {
      if (!turns[i].text || !turns[i].text[0]) continue;
      if (!first) b.put(',');
      first = false;
      bool addImg = isImage && i == lastUser;
      bool addFile = hasAttach && !isImage && i == lastUser;
      b.puts("{\"role\":\"");
      b.puts(turns[i].user ? "user" : "model");
      b.puts("\",\"parts\":[{\"text\":");
      emitTextWithOptionalFile(turns[i].text, addFile);
      b.put('}');
      if (addImg) {
        b.puts(",{\"inline_data\":{\"mime_type\":");
        b.putJsonStr(attach->mimeType);
        b.puts(",\"data\":\"");
        b.putBase64(attach->data, attach->len);
        b.puts("\"}}");
      }
      b.puts("]}");
    }
    b.puts("],\"generationConfig\":{\"maxOutputTokens\":512}}");
  } else {
    const char *m = (model && model[0]) ? model : kDefaultNvidiaModel;
    b.puts("{\"model\":");
    b.putJsonStr(m);
    b.puts(",\"messages\":[{\"role\":\"system\",\"content\":");
    b.putJsonStr(kSystemPrompt);
    b.puts("}");
    for (int i = 0; i < count; ++i) {
      if (!turns[i].text || !turns[i].text[0]) continue;
      bool addImg = isImage && i == lastUser;
      bool addFile = hasAttach && !isImage && i == lastUser;
      b.puts(",{\"role\":\"");
      b.puts(turns[i].user ? "user" : "assistant");
      b.puts("\",\"content\":");
      if (addImg) {
        b.puts("[{\"type\":\"text\",\"text\":");
        b.putJsonStr(turns[i].text);
        b.puts("},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:");
        b.putJsonStrRaw(attach->mimeType, strlen(attach->mimeType));
        b.puts(";base64,");
        b.putBase64(attach->data, attach->len);
        b.puts("\"}}]");
      } else {
        emitTextWithOptionalFile(turns[i].text, addFile);
      }
      b.put('}');
    }
    b.puts("],\"max_tokens\":512}");
  }

  if (b.overflow) {
    out[0] = '\0';
    return 0;
  }
  out[b.n] = '\0';
  return b.n;
}

bool extractReply(Provider provider, const char *json, size_t len, char *out, size_t cap, char *errOut, size_t errCap) {
  if (errOut && errCap) errOut[0] = '\0';
  if (!json || !len || !out || cap < 2) return false;
  out[0] = '\0';

  if (provider == Provider::Google) {
    // candidates[0].content.parts[...].text (concatenate non-thought text parts)
    JsonCur c{json, len, 0};
    if (findKey(c, "candidates") && enterArrayFirst(c) && findKey(c, "content") && findKey(c, "parts")) {
      c.skipWs();
      if (c.peek() == '[') {
        ++c.i;
        size_t total = 0;
        for (;;) {
          c.skipWs();
          if (c.eof() || c.peek() == ']') break;
          JsonCur part = c;
          if (!skipJsonValue(c)) break;
          // Skip thinking parts ("thought": true) if present
          JsonCur th = part;
          bool isThought = false;
          if (findKey(th, "thought")) {
            th.skipWs();
            if (th.i + 4 <= th.len && strncmp(th.s + th.i, "true", 4) == 0) isThought = true;
          }
          if (!isThought) {
            JsonCur tp = part;
            if (findKey(tp, "text")) {
              size_t got = 0;
              if (readJsonString(tp, out + total, cap - total, &got)) total += got;
            }
          }
          c.skipWs();
          if (c.peek() == ',') {
            ++c.i;
            continue;
          }
          break;
        }
        if (total > 0) {
          out[total < cap ? total : cap - 1] = '\0';
          return true;
        }
      }
    }
  } else {
    // choices[0].message.content
    JsonCur c{json, len, 0};
    if (findKey(c, "choices") && enterArrayFirst(c) && findKey(c, "message") && findKey(c, "content")) {
      size_t got = 0;
      if (readJsonString(c, out, cap, &got) && got > 0) return true;
    }
  }

  extractError(json, len, errOut, errCap);
  return false;
}

bool buildModelsUrl(Provider provider, char *out, size_t cap) {
  if (!out || cap < 16) return false;
  const char *u = provider == Provider::Google
                      ? "https://generativelanguage.googleapis.com/v1beta/models?pageSize=100"
                      : "https://integrate.api.nvidia.com/v1/models";
  if (strlen(u) + 1 > cap) return false;
  strcpy(out, u);
  return true;
}

int extractModels(Provider provider, const char *json, size_t len, char (*out)[80], int maxModels) {
  if (!json || !len || !out || maxModels <= 0) return 0;
  JsonCur c{json, len, 0};
  const char *arrKey = provider == Provider::Google ? "models" : "data";
  if (!findKey(c, arrKey)) return 0;
  c.skipWs();
  if (c.peek() != '[') return 0;
  ++c.i;
  int count = 0;
  for (;;) {
    c.skipWs();
    if (c.eof() || c.peek() == ']' || count >= maxModels) break;
    JsonCur elem = c;
    if (!skipJsonValue(c)) break;
    if (provider == Provider::Google) {
      // Only keep models that support generateContent
      JsonCur mth = elem;
      bool canGen = false;
      if (findKey(mth, "supportedGenerationMethods")) {
        mth.skipWs();
        if (mth.peek() == '[') {
          ++mth.i;
          for (;;) {
            mth.skipWs();
            if (mth.eof() || mth.peek() == ']') break;
            char method[48];
            if (!readJsonString(mth, method, sizeof(method))) break;
            if (strcmp(method, "generateContent") == 0) {
              canGen = true;
              break;
            }
            mth.skipWs();
            if (mth.peek() == ',') ++mth.i;
            else break;
          }
        }
      }
      if (canGen) {
        JsonCur nm = elem;
        char raw[96];
        if (findKey(nm, "name") && readJsonString(nm, raw, sizeof(raw))) {
          const char *id = strncmp(raw, "models/", 7) == 0 ? raw + 7 : raw;
          if (id[0]) {
            snprintf(out[count], 80, "%.79s", id);
            ++count;
          }
        }
      }
    } else {
      JsonCur nm = elem;
      char id[80];
      if (findKey(nm, "id") && readJsonString(nm, id, sizeof(id)) && id[0]) {
        snprintf(out[count], 80, "%s", id);
        ++count;
      }
    }
    c.skipWs();
    if (c.peek() == ',') {
      ++c.i;
      continue;
    }
    break;
  }
  return count;
}

size_t sanitizeForDisplay(const char *in, char *out, size_t cap) {
  if (!out || cap == 0) return 0;
  if (!in) {
    out[0] = '\0';
    return 0;
  }
  size_t n = 0;
  auto push = [&](char c) {
    if (n + 1 < cap) out[n++] = c;
  };
  auto pushStr = [&](const char *s) {
    while (*s && n + 1 < cap) out[n++] = *s++;
  };

  const unsigned char *p = reinterpret_cast<const unsigned char *>(in);
  bool lineStart = true;
  while (*p && n + 1 < cap) {
    // Strip leading markdown heading markers ("### ")
    if (lineStart && *p == '#') {
      const unsigned char *q = p;
      while (*q == '#') ++q;
      if (*q == ' ') {
        p = q + 1;
        lineStart = false;
        continue;
      }
    }
    // Convert leading "* " or "- " bullet to Montserrat bullet
    if (lineStart && (*p == '*' || *p == '-') && p[1] == ' ') {
      pushStr("\xE2\x80\xA2 ");
      p += 2;
      lineStart = false;
      continue;
    }
    // Strip bold/code markdown pairs (** and `)
    if (*p == '*' && p[1] == '*') {
      p += 2;
      lineStart = false;
      continue;
    }
    if (*p == '`') {
      ++p;
      lineStart = false;
      continue;
    }
    if (*p == '\r') {
      ++p;
      continue;
    }
    if (*p == '\n') {
      push('\n');
      lineStart = true;
      ++p;
      continue;
    }
    lineStart = false;
    if (*p < 0x80) {
      push(*p >= 0x20 || *p == '\t' ? (char)(*p == '\t' ? ' ' : *p) : ' ');
      ++p;
      continue;
    }
    // Keep degree (U+00B0), bullet (U+2022), Euro (U+20AC), and Albanian/Latin-1 accented letters (C3 80..BF)
    if (p[0] == 0xC2 && p[1] == 0xB0) {
      pushStr("\xC2\xB0");
      p += 2;
      continue;
    }
    if (p[0] == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
      push((char)p[0]);
      push((char)p[1]);
      p += 2;
      continue;
    }
    if (p[0] == 0xE2 && p[1] == 0x82 && p[2] == 0xAC) {
      pushStr("\xE2\x82\xAC");
      p += 3;
      continue;
    }
    if (p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0xA2) {
      pushStr("\xE2\x80\xA2");
      p += 3;
      continue;
    }
    // Map common UTF-8 punctuation to ASCII
    if (p[0] == 0xE2 && p[1] == 0x80 && p[2]) {
      unsigned char c2 = p[2];
      if (c2 == 0x98 || c2 == 0x99) push('\'');
      else if (c2 == 0x9C || c2 == 0x9D) push('"');
      else if (c2 == 0x93 || c2 == 0x94) push('-');
      else if (c2 == 0xA6) pushStr("...");
      else push(' ');
      p += 3;
      continue;
    }
    if (p[0] == 0xC2 && p[1] == 0xA0) { // NBSP
      push(' ');
      p += 2;
      continue;
    }
    // Skip any other multi-byte UTF-8 sequence cleanly
    if ((*p & 0xE0) == 0xC0 && p[1]) p += 2;
    else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) p += 3;
    else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) p += 4;
    else ++p;
  }
  // Trim trailing whitespace/newlines
  while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\n')) --n;
  out[n] = '\0';
  return n;
}

} // namespace aichat
} // namespace oslogic
