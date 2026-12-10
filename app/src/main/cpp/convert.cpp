// Offline TIFF -> 48-bit (16-bit/ch) Display P3 PNG engine, tuned for ARM64 NEON speed.
// Converts/tags RGB/RGBA TIFFs into Display P3 with both cICP and iCCP ("Display P3"),
// supports stripped & tiled TIFFs, LZW/Deflate/PackBits, EXIF orientation, and GPS-only eXIf.
#include <jni.h>
#include <zlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
using namespace std;
typedef vector<uint8_t> Buf;
#define FAIL(m) throw runtime_error(m)

static const uint8_t kDisplayP3Icc[480] = {
  0x00, 0x00, 0x01, 0xe0, 0x41, 0x50, 0x50, 0x4c, 0x02, 0x40, 0x00, 0x00, 0x6d, 0x6e, 0x74, 0x72,
  0x52, 0x47, 0x42, 0x20, 0x58, 0x59, 0x5a, 0x20, 0x07, 0xea, 0x00, 0x0c, 0x00, 0x09, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x61, 0x63, 0x73, 0x70, 0x41, 0x50, 0x50, 0x4c, 0x00, 0x00, 0x00, 0x00,
  0x41, 0x50, 0x50, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf6, 0xd6, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xd3, 0x2d,
  0x54, 0x32, 0x50, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x09, 0x64, 0x65, 0x73, 0x63, 0x00, 0x00, 0x00, 0xf0, 0x00, 0x00, 0x00, 0x65,
  0x63, 0x70, 0x72, 0x74, 0x00, 0x00, 0x01, 0x58, 0x00, 0x00, 0x00, 0x16, 0x77, 0x74, 0x70, 0x74,
  0x00, 0x00, 0x01, 0x70, 0x00, 0x00, 0x00, 0x14, 0x72, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0x84,
  0x00, 0x00, 0x00, 0x14, 0x67, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0x98, 0x00, 0x00, 0x00, 0x14,
  0x62, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0xac, 0x00, 0x00, 0x00, 0x14, 0x72, 0x54, 0x52, 0x43,
  0x00, 0x00, 0x01, 0xc0, 0x00, 0x00, 0x00, 0x20, 0x67, 0x54, 0x52, 0x43, 0x00, 0x00, 0x01, 0xc0,
  0x00, 0x00, 0x00, 0x20, 0x62, 0x54, 0x52, 0x43, 0x00, 0x00, 0x01, 0xc0, 0x00, 0x00, 0x00, 0x20,
  0x64, 0x65, 0x73, 0x63, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x44, 0x69, 0x73, 0x70,
  0x6c, 0x61, 0x79, 0x20, 0x50, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x74, 0x65, 0x78, 0x74, 0x00, 0x00, 0x00, 0x00,
  0x50, 0x75, 0x62, 0x6c, 0x69, 0x63, 0x20, 0x44, 0x6f, 0x6d, 0x61, 0x69, 0x6e, 0x00, 0x00, 0x00,
  0x58, 0x59, 0x5a, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf3, 0x51, 0x00, 0x01, 0x00, 0x00,
  0x00, 0x01, 0x16, 0xcd, 0x58, 0x59, 0x5a, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x83, 0xdf,
  0x00, 0x00, 0x3d, 0xbf, 0xff, 0xff, 0xff, 0xbb, 0x58, 0x59, 0x5a, 0x20, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x4a, 0xbf, 0x00, 0x00, 0xb1, 0x37, 0x00, 0x00, 0x0a, 0xb9, 0x58, 0x59, 0x5a, 0x20,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x38, 0x00, 0x00, 0x11, 0x0b, 0x00, 0x00, 0xc8, 0xb9,
  0x70, 0x61, 0x72, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x02, 0x66, 0x66,
  0x00, 0x00, 0xf2, 0xa7, 0x00, 0x00, 0x0d, 0x59, 0x00, 0x00, 0x13, 0xd0, 0x00, 0x00, 0x0a, 0x5b
};

template<class F> static void par(int n, F f) {
  if (n <= 0) return;
  atomic<int> next{0}; atomic<bool> bad{false}; string err; mutex m;
  auto work = [&] { try { for (int k; !bad && (k = next++) < n;) f(k); }
    catch (exception& e) { lock_guard<mutex> l(m); if (!bad) { err = e.what(); bad = true; } } };
  int nt = min<int>(max(1u, thread::hardware_concurrency()), n);
  vector<thread> t; for (int i = 1; i < nt; i++) t.emplace_back(work);
  work(); for (auto& x : t) x.join();
  if (bad) FAIL(err);
}

static void lzw(const uint8_t* s, size_t sn, uint8_t* out, size_t n) {
  int32_t pre[4096]; uint8_t suf[4096], fc[4096]; uint16_t len[4096];
  for (int i = 0; i < 256; i++) { suf[i] = fc[i] = i; len[i] = 1; pre[i] = -1; }
  size_t op = 0, bp = 0, total = sn * 8; int bits = 9, next = 258, old = -1;
  while (bp + bits <= total && op < n) {
    size_t p = bp >> 3;
    uint32_t v = (p < sn ? s[p] << 16 : 0) | (p + 1 < sn ? s[p + 1] << 8 : 0) | (p + 2 < sn ? s[p + 2] : 0);
    int code = (v >> (24 - (bp & 7) - bits)) & ((1 << bits) - 1); bp += bits;
    if (code == 257) break;
    if (code == 256) { bits = 9; next = 258; old = -1; continue; }
    if (old >= 0 && next < 4096) {
      pre[next] = old; suf[next] = code < next ? fc[code] : fc[old]; fc[next] = fc[old]; len[next] = len[old] + 1; next++;
    }
    if (code < next) { int l = len[code]; size_t q = op + l - 1; for (int k = code; k >= 0; k = pre[k]) { if (q < n) out[q] = suf[k]; q--; } op += l; }
    old = code; bits = next >= 2047 ? 12 : next >= 1023 ? 11 : next >= 511 ? 10 : 9;
  }
}

static void packbits(const uint8_t* s, size_t sn, uint8_t* o, size_t n) {
  size_t i = 0, p = 0;
  while (i < sn && p < n) { int c = (int8_t)s[i++];
    if (c >= 0) { for (int k = 0; k <= c && i < sn && p < n; k++) o[p++] = s[i++]; }
    else if (c != -128 && i < sn) { uint8_t v = s[i++]; for (int k = 0; k < 1 - c && p < n; k++) o[p++] = v; } }
}

static uint16_t rdBe16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rdBe32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static int32_t rdBeS32(const uint8_t* p) { return (int32_t)rdBe32(p); }

struct Img {
  int w = 0, h = 0, ch = 0, src = 0;
  unique_ptr<uint16_t[]> px;
  const uint8_t* icc = nullptr; uint32_t iccn = 0;
  bool writeP3Cicp = false;
  string colorTag;
  Buf exif;
};

static string detectColorSpace(const uint8_t* icc, uint32_t n) {
  if (!icc || n < 132) return "";
  string hay;
  uint32_t tc = rdBe32(icc + 128);
  if (132 + (uint64_t)tc * 12 <= n) {
    for (uint32_t i = 0; i < tc; i++) {
      const uint8_t* te = icc + 132 + i * 12;
      if (!memcmp(te, "desc", 4)) {
        uint32_t off = rdBe32(te + 4), sz = rdBe32(te + 8);
        if ((uint64_t)off + sz <= n && sz > 12) {
          for (uint32_t k = 8; k < sz; k++) {
            char c = (char)icc[off + k];
            if (c >= 32 && c < 127) hay.push_back((char)tolower((unsigned char)c));
          }
        }
      }
    }
  }
  if (hay.find("display p3") != string::npos || hay.find("p3") != string::npos) return "Display P3";
  if (hay.find("prophoto") != string::npos || hay.find("romm") != string::npos) return "ProPhoto RGB";
  if (hay.find("adobe rgb") != string::npos || hay.find("adobergb") != string::npos) return "Adobe RGB";
  if (hay.find("srgb") != string::npos) return "sRGB";
  return "ICC";
}

struct IccTrc {
  int kind = 0; // 0=gamma, 1=para, 2=lut
  double g = 2.2, a = 1, b = 0, c = 0, d = 0, e = 0, f = 0;
  vector<double> lut;
  double eval(double x) const {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    if (kind == 0) return pow(x, g);
    if (kind == 1) return (x >= d) ? (pow(a * x + b, g) + e) : (c * x + f);
    double pos = x * (lut.size() - 1);
    size_t idx = (size_t)pos;
    if (idx >= lut.size() - 1) return lut.back();
    double frac = pos - idx;
    return lut[idx] * (1.0 - frac) + lut[idx + 1] * frac;
  }
};

struct IccProfileData {
  double M[3][3]{};
  IccTrc trc[3];
  bool valid = false;
};

static bool parseIccProfile(const uint8_t* icc, uint32_t n, IccProfileData& out) {
  if (!icc || n < 132) return false;
  uint32_t tc = rdBe32(icc + 128);
  if (132 + (uint64_t)tc * 12 > n) return false;
  auto findTag = [&](const char* sig, uint32_t& off, uint32_t& sz) -> bool {
    for (uint32_t i = 0; i < tc; i++) {
      const uint8_t* te = icc + 132 + i * 12;
      if (!memcmp(te, sig, 4)) {
        off = rdBe32(te + 4); sz = rdBe32(te + 8);
        return (uint64_t)off + sz <= n;
      }
    }
    return false;
  };
  const char* xyzTags[3] = {"rXYZ", "gXYZ", "bXYZ"};
  for (int c = 0; c < 3; c++) {
    uint32_t off, sz;
    if (!findTag(xyzTags[c], off, sz) || sz < 20 || memcmp(icc + off, "XYZ ", 4)) return false;
    out.M[0][c] = rdBeS32(icc + off + 8) / 65536.0;
    out.M[1][c] = rdBeS32(icc + off + 12) / 65536.0;
    out.M[2][c] = rdBeS32(icc + off + 16) / 65536.0;
  }
  const char* trcTags[3] = {"rTRC", "gTRC", "bTRC"};
  for (int c = 0; c < 3; c++) {
    uint32_t off, sz;
    if (!findTag(trcTags[c], off, sz) || sz < 12) return false;
    if (!memcmp(icc + off, "curv", 4)) {
      uint32_t cnt = rdBe32(icc + off + 8);
      if (cnt == 0) { out.trc[c].kind = 0; out.trc[c].g = 1.0; }
      else if (cnt == 1 && sz >= 14) { out.trc[c].kind = 0; out.trc[c].g = rdBe16(icc + off + 12) / 256.0; }
      else if (cnt > 1 && sz >= 12 + cnt * 2) {
        out.trc[c].kind = 2; out.trc[c].lut.resize(cnt);
        for (uint32_t k = 0; k < cnt; k++) out.trc[c].lut[k] = rdBe16(icc + off + 12 + k * 2) / 65535.0;
      } else return false;
    } else if (!memcmp(icc + off, "para", 4) && sz >= 16) {
      uint16_t ft = rdBe16(icc + off + 8);
      auto s15 = [&](uint32_t k) { return (off + 12 + k * 4 + 4 <= n) ? rdBeS32(icc + off + 12 + k * 4) / 65536.0 : 0.0; };
      out.trc[c].kind = 1; out.trc[c].g = s15(0);
      if (ft == 0) out.trc[c].kind = 0;
      else if (ft == 1 && sz >= 24) { out.trc[c].a = s15(1); out.trc[c].b = s15(2); out.trc[c].d = -out.trc[c].b / out.trc[c].a; }
      else if (ft == 2 && sz >= 28) { out.trc[c].a = s15(1); out.trc[c].b = s15(2); out.trc[c].e = s15(3); out.trc[c].d = -out.trc[c].b / out.trc[c].a; }
      else if (ft == 3 && sz >= 32) { out.trc[c].a = s15(1); out.trc[c].b = s15(2); out.trc[c].c = s15(3); out.trc[c].d = s15(4); }
      else if (ft == 4 && sz >= 40) { out.trc[c].a = s15(1); out.trc[c].b = s15(2); out.trc[c].c = s15(3); out.trc[c].d = s15(4); out.trc[c].e = s15(5); out.trc[c].f = s15(6); }
      else return false;
    } else return false;
  }
  out.valid = true;
  return true;
}

static void matMul3(const double A[3][3], const double B[3][3], double C[3][3]) {
  for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
    C[i][j] = A[i][0] * B[0][j] + A[i][1] * B[1][j] + A[i][2] * B[2][j];
  }
}

// Convert any RGB/RGBA TIFF into 48-bit Display P3 (keeping native Display P3 pixels untouched)
static void convertToDisplayP3(Img& im) {
  if (im.ch < 3) return;
  im.writeP3Cicp = true;

  string cs = (im.icc && im.iccn > 128) ? detectColorSpace(im.icc, im.iccn) : "";
  if (cs == "Display P3") {
    im.colorTag = "48b P3";
    return; // Already Display P3: keep exact original 16-bit pixels + original ICC + cICP
  }

  // Bradford D50 -> D65
  static const double D50_to_D65[3][3] = {
    { 0.9555766, -0.0230393,  0.0631636},
    {-0.0282895,  1.0099416,  0.0210077},
    { 0.0122982, -0.0204830,  1.3299098}
  };
  // CIE XYZ (D65) -> Linear Display P3
  static const double XYZ_to_P3[3][3] = {
    { 2.4934969, -0.9313836, -0.4027108},
    {-0.8294890,  1.7626641,  0.0236247},
    { 0.0358458, -0.0761724,  0.9568845}
  };
  // Linear sRGB (D65) -> Linear Display P3 (used when input TIFF is untagged)
  static const double sRGB_to_P3[3][3] = {
    { 0.8224620,  0.1775380,  0.0000000},
    { 0.0331942,  0.9668058,  0.0000000},
    { 0.0170826,  0.0723974,  0.9105200}
  };

  float T[3][3];
  vector<float> lutR(65536), lutG(65536), lutB(65536);

  IccProfileData icc;
  if (im.icc && im.iccn > 128 && parseIccProfile(im.icc, im.iccn, icc)) {
    double tmp[3][3], Td[3][3];
    matMul3(D50_to_D65, icc.M, tmp);
    matMul3(XYZ_to_P3, tmp, Td);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) T[i][j] = (float)Td[i][j];
    par(4, [&](int chunk) {
      int i0 = chunk * 16384, i1 = i0 + 16384;
      for (int i = i0; i < i1; i++) {
        double x = i / 65535.0;
        lutR[i] = (float)icc.trc[0].eval(x);
        lutG[i] = (float)icc.trc[1].eval(x);
        lutB[i] = (float)icc.trc[2].eval(x);
      }
    });
    im.colorTag = (cs.empty() ? "48b P3" : "48b " + cs + "->P3");
  } else {
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) T[i][j] = (float)sRGB_to_P3[i][j];
    par(4, [&](int chunk) {
      int i0 = chunk * 16384, i1 = i0 + 16384;
      for (int i = i0; i < i1; i++) {
        double x = i / 65535.0;
        float lin = (float)(x <= 0.04045 ? (x / 12.92) : pow((x + 0.055) / 1.055, 2.4));
        lutR[i] = lutG[i] = lutB[i] = lin;
      }
    });
    im.colorTag = "48b sRGB->P3";
  }

  auto p3Oetf = [](float u) -> uint16_t {
    if (u <= 0.0f) return 0;
    if (u >= 1.0f) return 65535;
    float v = (u <= 0.0031308f) ? (12.92f * u) : (1.055f * powf(u, 1.0f / 2.4f) - 0.055f);
    int q = (int)lrintf(v * 65535.0f);
    return (uint16_t)(q < 0 ? 0 : q > 65535 ? 65535 : q);
  };

  const int w = im.w, h = im.h, ch = im.ch;
  uint16_t* px = im.px.get();
  const float* lrA = lutR.data();
  const float* lgA = lutG.data();
  const float* lbA = lutB.data();

  par(h, [&](int y) {
    uint16_t* row = px + (size_t)y * w * ch;
    for (int x = 0; x < w; x++) {
      float lr = lrA[row[x * ch]];
      float lg = lgA[row[x * ch + 1]];
      float lb = lbA[row[x * ch + 2]];
      row[x * ch]     = p3Oetf(T[0][0] * lr + T[0][1] * lg + T[0][2] * lb);
      row[x * ch + 1] = p3Oetf(T[1][0] * lr + T[1][1] * lg + T[1][2] * lb);
      row[x * ch + 2] = p3Oetf(T[2][0] * lr + T[2][1] * lg + T[2][2] * lb);
    }
  });

  im.icc = kDisplayP3Icc;
  im.iccn = sizeof(kDisplayP3Icc);
}

static void applyExifOrientation(Img& im, int orient) {
  if (orient < 2 || orient > 8) return;
  const int w = im.w, h = im.h, ch = im.ch;
  const int nw = (orient >= 5) ? h : w;
  const int nh = (orient >= 5) ? w : h;
  unique_ptr<uint16_t[]> dst(new uint16_t[(size_t)nw * nh * ch]);
  const uint16_t* s = im.px.get();
  uint16_t* d = dst.get();
  par(h, [&](int y) {
    for (int x = 0; x < w; x++) {
      int nx = x, ny = y;
      switch (orient) {
        case 2: nx = w - 1 - x; ny = y; break;
        case 3: nx = w - 1 - x; ny = h - 1 - y; break;
        case 4: nx = x; ny = h - 1 - y; break;
        case 5: nx = y; ny = x; break;
        case 6: nx = h - 1 - y; ny = x; break;
        case 7: nx = h - 1 - y; ny = w - 1 - x; break;
        case 8: nx = y; ny = w - 1 - x; break;
      }
      const uint16_t* sp = s + ((size_t)y * w + x) * ch;
      uint16_t* dp = d + ((size_t)ny * nw + nx) * ch;
      for (int c = 0; c < ch; c++) dp[c] = sp[c];
    }
  });
  im.px = std::move(dst);
  im.w = nw; im.h = nh;
}


static Buf extractGpsExif(const uint8_t* d, size_t n, bool le, uint32_t gpsOff) {
  if (!gpsOff || (uint64_t)gpsOff + 2 > n) return {};
  auto u16 = [&](size_t o) -> uint16_t { return le ? (uint16_t)(d[o] | (d[o + 1] << 8)) : (uint16_t)((d[o] << 8) | d[o + 1]); };
  auto u32 = [&](size_t o) -> uint32_t { return le ? ((uint32_t)u16(o) | ((uint32_t)u16(o + 2) << 16)) : (((uint32_t)u16(o) << 16) | u16(o + 2)); };

  uint16_t cnt = u16(gpsOff);
  if (cnt == 0 || cnt > 128 || (uint64_t)gpsOff + 2 + (uint64_t)cnt * 12 > n) return {};

  static const int tsz[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8};
  struct GpsTag { uint16_t tag, ty; uint32_t count; Buf data; };
  vector<GpsTag> tags;
  tags.reserve(cnt);

  for (uint16_t i = 0; i < cnt; i++) {
    size_t e = (size_t)gpsOff + 2 + (size_t)i * 12;
    uint16_t tag = u16(e), ty = u16(e + 2);
    uint32_t count = u32(e + 4);
    if (ty == 0 || ty > 12 || count == 0 || count > 65536) continue;
    uint64_t by64 = (uint64_t)tsz[ty] * count;
    if (by64 == 0 || by64 > 65536) continue;
    size_t by = (size_t)by64;
    Buf data(by);
    if (by <= 4) {
      memcpy(data.data(), d + e + 8, by);
    } else {
      uint32_t off = u32(e + 8);
      if ((uint64_t)off + by > n) continue;
      memcpy(data.data(), d + off, by);
    }
    tags.push_back({tag, ty, count, std::move(data)});
  }
  if (tags.empty()) return {};

  sort(tags.begin(), tags.end(), [](const GpsTag& a, const GpsTag& b) { return a.tag < b.tag; });
  vector<GpsTag> uniq;
  uniq.reserve(tags.size());
  for (auto& t : tags) {
    if (uniq.empty() || uniq.back().tag != t.tag) uniq.push_back(std::move(t));
  }

  const uint32_t ifd0Off = 8;
  const uint32_t gpsIfdOff = ifd0Off + 2 + 2 * 12 + 4; // 38
  const uint32_t dataStart = gpsIfdOff + 2 + (uint32_t)uniq.size() * 12 + 4;

  Buf out(dataStart, 0);
  auto wr16 = [&](size_t o, uint16_t v) {
    if (le) { out[o] = (uint8_t)v; out[o + 1] = (uint8_t)(v >> 8); }
    else    { out[o] = (uint8_t)(v >> 8); out[o + 1] = (uint8_t)v; }
  };
  auto wr32 = [&](size_t o, uint32_t v) {
    if (le) { wr16(o, (uint16_t)v); wr16(o + 2, (uint16_t)(v >> 16)); }
    else    { wr16(o, (uint16_t)(v >> 16)); wr16(o + 2, (uint16_t)v); }
  };

  // TIFF Header
  if (le) { out[0] = 'I'; out[1] = 'I'; } else { out[0] = 'M'; out[1] = 'M'; }
  wr16(2, 42);
  wr32(4, ifd0Off);

  // IFD0: Orientation=1 (0x0112) + GPSInfoIFDPointer (0x8825)
  wr16(ifd0Off, 2);
  wr16(ifd0Off + 2, 0x0112); wr16(ifd0Off + 4, 3); wr32(ifd0Off + 6, 1); wr16(ifd0Off + 10, 1);
  wr16(ifd0Off + 14, 0x8825); wr16(ifd0Off + 16, 4); wr32(ifd0Off + 18, 1); wr32(ifd0Off + 22, gpsIfdOff);
  wr32(ifd0Off + 26, 0);

  // GPS IFD
  wr16(gpsIfdOff, (uint16_t)uniq.size());
  for (size_t i = 0; i < uniq.size(); i++) {
    size_t e = gpsIfdOff + 2 + i * 12;
    const auto& t = uniq[i];
    wr16(e, t.tag);
    wr16(e + 2, t.ty);
    wr32(e + 4, t.count);
    if (t.data.size() <= 4) {
      memcpy(out.data() + e + 8, t.data.data(), t.data.size());
    } else {
      uint32_t valOff = (uint32_t)out.size();
      wr32(e + 8, valOff);
      out.insert(out.end(), t.data.begin(), t.data.end());
      if (t.data.size() & 1) out.push_back(0);
    }
  }
  wr32(gpsIfdOff + 2 + uniq.size() * 12, 0);
  return out;
}

static Img decode(const uint8_t* d, size_t n) {
  if (n < 8) FAIL("Not a TIFF file");
  bool le = d[0] == 'I' && d[1] == 'I'; if (!le && !(d[0] == 'M' && d[1] == 'M')) FAIL("Not a TIFF file");
  auto u16 = [&](size_t o) -> uint32_t { if (o + 2 > n) FAIL("Truncated TIFF"); return le ? d[o] | d[o + 1] << 8 : d[o] << 8 | d[o + 1]; };
  auto u32 = [&](size_t o) -> uint32_t { return le ? u16(o) | u16(o + 2) << 16 : u16(o) << 16 | u16(o + 2); };
  if (u16(2) != 42) FAIL("BigTIFF unsupported");
  struct Tg { uint32_t off, cnt; int ty; }; map<int, Tg> T;
  static const int sz[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
  size_t ifd = u32(4); int ne = u16(ifd);
  for (int i = 0; i < ne; i++) {
    size_t e = ifd + 2 + (size_t)i * 12; int ty = u16(e + 2); uint32_t cnt = u32(e + 4);
    size_t by = (ty < 14 ? sz[ty] : 1) * (size_t)cnt;
    T[u16(e)] = {by > 4 ? u32(e + 8) : (uint32_t)(e + 8), cnt, ty};
  }
  auto arr = [&](int tag) {
    vector<uint32_t> v; auto it = T.find(tag); if (it == T.end()) return v;
    for (uint32_t k = 0; k < it->second.cnt; k++) v.push_back(it->second.ty == 3 ? u16(it->second.off + k * 2) : u32(it->second.off + k * 4));
    return v;
  };
  auto g = [&](int tag, uint32_t def) { auto v = arr(tag); return v.empty() ? def : v[0]; };

  Img im;
  uint32_t w = g(256, 0), h = g(257, 0), spp = g(277, 1), comp = g(259, 1), photo = g(262, 1), pred = g(317, 1);
  uint32_t orient = g(274, 1);
  auto bpa = arr(258); if (bpa.empty()) FAIL("Missing bit depth");
  uint32_t bps = bpa[0]; for (auto x : bpa) if (x != bps) FAIL("Mixed bit depths unsupported");
  if (!w || !h) FAIL("Missing image size");
  if (bps != 8 && bps != 16) FAIL("Only 8-bit or 16-bit TIFFs supported");
  if (g(339, 1) != 1) FAIL("Float/signed TIFF unsupported");
  if (g(284, 1) != 1) FAIL("Planar TIFF unsupported");
  if (pred > 2) FAIL("Float predictor unsupported");
  if (!((photo < 2 && spp <= 2) || (photo == 2 && (spp == 3 || spp == 4)))) FAIL("Unsupported colour model");

  size_t row = (size_t)w * spp;
  im.px.reset(new uint16_t[row * h]);
  uint16_t* px = im.px.get();
  uint32_t mask = bps == 16 ? 0xffff : 255;

  auto decompressChunk = [&](const uint8_t* src, size_t sn, size_t need, Buf& tmp) -> const uint8_t* {
    if (comp == 1) { if (sn < need) FAIL("Short image chunk"); return src; }
    if (comp == 5) { tmp.resize(need); lzw(src, sn, tmp.data(), need); return tmp.data(); }
    if (comp == 8 || comp == 32946) { tmp.resize(need); uLongf dl = need; if (uncompress(tmp.data(), &dl, src, sn) != Z_OK) FAIL("Deflate error"); return tmp.data(); }
    if (comp == 32773) { tmp.resize(need); packbits(src, sn, tmp.data(), need); return tmp.data(); }
    FAIL("Unsupported TIFF compression");
  };

  if (T.count(322) && T.count(323)) {
    uint32_t tw = g(322, 0), th = g(323, 0);
    if (!tw || !th) FAIL("Invalid tile dimensions");
    auto offs = arr(324), cnts = arr(325);
    uint32_t tilesX = (w + tw - 1) / tw, tilesY = (h + th - 1) / th;
    size_t ntiles = (size_t)tilesX * tilesY;
    if (offs.size() < ntiles || cnts.size() != offs.size()) FAIL("Corrupt tile table");
    size_t tileRow = (size_t)tw * spp, tileCnt = (size_t)th * tileRow, need = tileCnt * bps / 8;
    par((int)ntiles, [&](int t) {
      uint32_t tx = (uint32_t)t % tilesX, ty = (uint32_t)t / tilesX;
      uint32_t x0 = tx * tw, y0 = ty * th;
      size_t sn = cnts[t]; if ((uint64_t)offs[t] + sn > n) FAIL("Truncated tile data");
      Buf tmp; const uint8_t* b = decompressChunk(d + offs[t], sn, need, tmp);
      vector<uint16_t> tile(tileCnt);
      if (bps == 8) for (size_t i = 0; i < tileCnt; i++) tile[i] = b[i];
      else if (le) memcpy(tile.data(), b, tileCnt * 2);
      else for (size_t i = 0; i < tileCnt; i++) tile[i] = (uint16_t)((b[2 * i] << 8) | b[2 * i + 1]);
      if (pred == 2) for (uint32_t y = 0; y < th; y++) { uint16_t* r = tile.data() + y * tileRow; for (size_t i = spp; i < tileRow; i++) r[i] = (r[i] + r[i - spp]) & mask; }
      if (bps == 8) for (size_t i = 0; i < tileCnt; i++) tile[i] *= 257;
      uint32_t validW = min(tw, w - x0), validH = min(th, h - y0);
      size_t copyN = (size_t)validW * spp;
      for (uint32_t y = 0; y < validH; y++) memcpy(px + ((size_t)(y0 + y) * w + x0) * spp, tile.data() + (size_t)y * tileRow, copyN * sizeof(uint16_t));
    });
  } else {
    uint32_t rps = g(278, h); if (!rps) rps = h;
    auto offs = arr(273), cnts = arr(279); if (offs.empty()) FAIL("No image data");
    if (cnts.empty() && offs.size() == 1) cnts = {(uint32_t)(n - offs[0])};
    if (cnts.size() != offs.size() || (uint64_t)offs.size() * rps < h) FAIL("Corrupt strip table");
    int ns = (int)offs.size();
    par(ns, [&](int s) {
      int64_t r0 = (int64_t)s * rps, rows = min<int64_t>(rps, (int64_t)h - r0); if (rows <= 0) return;
      size_t cnt = (size_t)rows * row, need = cnt * bps / 8; size_t sn = cnts[s];
      if ((uint64_t)offs[s] + sn > n) FAIL("Truncated strip data");
      Buf tmp; const uint8_t* b = decompressChunk(d + offs[s], sn, need, tmp);
      uint16_t* o = px + r0 * row;
      if (bps == 8) for (size_t i = 0; i < cnt; i++) o[i] = b[i];
      else if (le) memcpy(o, b, cnt * 2);
      else for (size_t i = 0; i < cnt; i++) o[i] = (uint16_t)((b[2 * i] << 8) | b[2 * i + 1]);
      if (pred == 2) for (int64_t y = 0; y < rows; y++) { uint16_t* r = o + y * row; for (size_t i = spp; i < row; i++) r[i] = (r[i] + r[i - spp]) & mask; }
      if (bps == 8) for (size_t i = 0; i < cnt; i++) o[i] *= 257;
    });
  }

  if (photo == 0 && spp == 1) for (size_t i = 0; i < row * h; i++) px[i] = 65535 - px[i];
  auto ic = T.find(34675);
  if (ic != T.end() && (uint64_t)ic->second.off + ic->second.cnt <= n) {
    im.icc = d + ic->second.off; im.iccn = ic->second.cnt;
  }
  uint32_t gpsOff = g(34853, 0);
  if (gpsOff) im.exif = extractGpsExif(d, n, le, gpsOff);
  im.w = (int)w; im.h = (int)h; im.ch = (int)spp; im.src = (int)bps;
  if (orient >= 2 && orient <= 8) applyExifOrientation(im, (int)orient);
  return im;
}

static inline int paeth(int a, int b, int c) { int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c); return pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
static inline int sc(int d) { return d < 128 ? d : 256 - d; }
static void be32(uint8_t* o, uint32_t v) { o[0] = v >> 24; o[1] = v >> 16; o[2] = v >> 8; o[3] = v; }

static uint32_t adlerCombine(uint32_t a1, uint32_t a2, size_t len2) {
  const uint32_t B = 65521; uint32_t rem = len2 % B, s1 = a1 & 0xffff, s2 = rem * s1 % B;
  s1 += (a2 & 0xffff) + B - 1; s2 += ((a1 >> 16) & 0xffff) + ((a2 >> 16) & 0xffff) + B - rem;
  if (s1 >= B) s1 -= B;
  if (s1 >= B) s1 -= B;
  if (s2 >= (B << 1)) s2 -= (B << 1);
  if (s2 >= B) s2 -= B;
  return s1 | (s2 << 16);
}

static string encode(Img& im, int fd) {
  const int w = im.w, h = im.h, ch = im.ch;
  const size_t bpp = (size_t)ch * 2, rb = (size_t)w * bpp, rowN = (size_t)w * ch;
  const int rpb = (int)max<size_t>(1, (2u << 20) / (rb + 1)), nb = (h + rpb - 1) / rpb;
  struct R { Buf d; uint32_t ad = 1; size_t ul = 0; bool ok = false; };
  vector<R> res(nb); mutex mu; condition_variable cv; bool fin = false; string werr;

  thread pool([&] {
    try { par(nb, [&](int b) {
      int y0 = b * rpb, y1 = min(h, y0 + rpb);
      Buf raw((size_t)(y1 - y0) * (rb + 1)), cur(rb), prev(rb, 0), f1(rb), f2(rb), f4(rb);

      auto swp = [&](int y, Buf& o) {
        const uint16_t* p = im.px.get() + (size_t)y * rowN;
#if defined(__aarch64__)
        size_t i = 0;
        const uint8_t* src8 = (const uint8_t*)p;
        uint8_t* dst8 = o.data();
        for (; i + 8 <= rowN; i += 8) {
          uint8x16_t v = vld1q_u8(src8 + i * 2);
          vst1q_u8(dst8 + i * 2, vrev16q_u8(v));
        }
        for (; i < rowN; i++) { o[2 * i] = p[i] >> 8; o[2 * i + 1] = (uint8_t)p[i]; }
#else
        for (size_t i = 0; i < rowN; i++) { o[2 * i] = p[i] >> 8; o[2 * i + 1] = (uint8_t)p[i]; }
#endif
      };

      if (y0 > 0) swp(y0 - 1, prev);
      for (int y = y0; y < y1; y++) {
        swp(y, cur);
        size_t s1 = 0, s2 = 0, s4 = 0;
#if defined(__aarch64__)
        size_t i = 0;
        uint32x4_t acc2 = vdupq_n_u32(0);
        for (; i + 16 <= rb; i += 16) {
          uint8x16_t vx = vld1q_u8(cur.data() + i);
          uint8x16_t vu = vld1q_u8(prev.data() + i);
          uint8x16_t d2 = vsubq_u8(vx, vu);
          vst1q_u8(f2.data() + i, d2);
          uint8x16_t a2 = vminq_u8(d2, vsubq_u8(vdupq_n_u8(0), d2));
          acc2 = vaddq_u32(acc2, vpaddlq_u16(vpaddlq_u8(a2)));
        }
        s2 += vaddvq_u32(acc2);
        for (; i < rb; i++) { uint8_t d2 = cur[i] - prev[i]; f2[i] = d2; s2 += sc(d2); }
        for (size_t j = 0; j < rb; j++) {
          int a = j >= bpp ? cur[j - bpp] : 0, u = prev[j], c = j >= bpp ? prev[j - bpp] : 0, x = cur[j];
          uint8_t d1 = x - a, d4 = x - paeth(a, u, c);
          f1[j] = d1; f4[j] = d4; s1 += sc(d1); s4 += sc(d4);
        }
#else
        for (size_t i = 0; i < rb; i++) {
          int a = i >= bpp ? cur[i - bpp] : 0, u = prev[i], c = i >= bpp ? prev[i - bpp] : 0, x = cur[i];
          uint8_t d1 = x - a, d2 = x - u, d4 = x - paeth(a, u, c);
          f1[i] = d1; f2[i] = d2; f4[i] = d4; s1 += sc(d1); s2 += sc(d2); s4 += sc(d4);
        }
#endif
        uint8_t* o = &raw[(size_t)(y - y0) * (rb + 1)];
        const Buf* f = &f1; o[0] = 1; size_t s = s1;
        if (s2 < s) { f = &f2; o[0] = 2; s = s2; }
        if (s4 < s) { f = &f4; o[0] = 4; }
        memcpy(o + 1, f->data(), rb);
        cur.swap(prev);
      }

      z_stream z{}; deflateInit2(&z, 4, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
      R& r = res[b]; r.d.resize(deflateBound(&z, raw.size()) + 64);
      z.next_in = raw.data(); z.avail_in = (uInt)raw.size(); z.next_out = r.d.data(); z.avail_out = (uInt)r.d.size();
      int rc = deflate(&z, b == nb - 1 ? Z_FINISH : Z_SYNC_FLUSH);
      r.d.resize(r.d.size() - z.avail_out); deflateEnd(&z);
      if (rc != Z_OK && rc != Z_STREAM_END) FAIL("Deflate failed");
      r.ad = adler32(1, raw.data(), (uInt)raw.size()); r.ul = raw.size();
      { lock_guard<mutex> l(mu); r.ok = true; } cv.notify_all();
    }); } catch (exception& e) { lock_guard<mutex> l(mu); werr = e.what(); }
    { lock_guard<mutex> l(mu); fin = true; } cv.notify_all();
  });

  auto wr = [&](const void* p, size_t n) { const uint8_t* q = (const uint8_t*)p; while (n) { ssize_t k = write(fd, q, n); if (k <= 0) FAIL("Write error"); q += k; n -= k; } };
  auto put = [&](const char* t, const uint8_t* p, size_t n) {
    uint8_t hd[8], ft[4]; be32(hd, (uint32_t)n); memcpy(hd + 4, t, 4); wr(hd, 8); if (n) wr(p, n);
    uLong c = crc32(0, (const Bytef*)t, 4); if (n) c = crc32(c, p, (uInt)n); be32(ft, (uint32_t)c); wr(ft, 4);
  };

  try {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10}, ct[5] = {0, 0, 4, 2, 6};
    wr(sig, 8);
    uint8_t ih[13]; be32(ih, w); be32(ih + 4, h); ih[8] = 16; ih[9] = ct[ch]; ih[10] = ih[11] = ih[12] = 0;
    put("IHDR", ih, 13);

    if (im.writeP3Cicp) {
      // Display P3: Color primaries 12, Transfer 13 (sRGB), Matrix 0, Full range 1
      uint8_t cicp[4] = {12, 13, 0, 1};
      put("cICP", cicp, 4);
    }

    bool icc = im.icc && im.iccn > 128 && !memcmp(im.icc + 16, ch < 3 ? "GRAY" : "RGB ", 4);
    if (icc) {
      const char* profName = (im.icc == kDisplayP3Icc) ? "Display P3" : "ICC profile";
      size_t pn = strlen(profName);
      uLongf zl = compressBound(im.iccn);
      Buf z(pn + 2 + zl);
      memcpy(z.data(), profName, pn);
      z[pn] = 0; z[pn + 1] = 0;
      compress(z.data() + pn + 2, &zl, im.icc, im.iccn);
      put("iCCP", z.data(), pn + 2 + zl);
    }

    if (!im.exif.empty()) {
      put("eXIf", im.exif.data(), im.exif.size());
    }

    const uint8_t zh[2] = {0x78, 0x01}; put("IDAT", zh, 2); uint32_t ad = 1;
    for (int b = 0; b < nb; b++) {
      unique_lock<mutex> l(mu); cv.wait(l, [&] { return res[b].ok || fin; });
      if (!res[b].ok) FAIL(werr.empty() ? "Encode failed" : werr);
      Buf d; d.swap(res[b].d); uint32_t a = res[b].ad; size_t ul = res[b].ul; l.unlock();
      ad = adlerCombine(ad, a, ul); put("IDAT", d.data(), d.size());
    }
    uint8_t t[4]; be32(t, ad); put("IDAT", t, 4); put("IEND", t, 0);
    fsync(fd);
    pool.join();
    static const char* nm[] = {"", "G", "GA", "RGB", "RGBA"};
    return to_string(w) + "x" + to_string(h) + " " + (im.colorTag.empty() ? ("16b " + string(nm[ch])) : im.colorTag) + (im.exif.empty() ? "" : " +GPS");
  } catch (...) { pool.join(); throw; }
}

extern "C" JNIEXPORT jstring JNICALL Java_com_example_tiff2png_Native_convert(JNIEnv* env, jobject, jint in, jint out) {
  try {
    struct stat st; if (fstat(in, &st) || st.st_size < 8) FAIL("Cannot read input file");
    size_t sz = st.st_size; Buf mem; const uint8_t* base;
    void* m = mmap(nullptr, sz, PROT_READ, MAP_PRIVATE, in, 0);
    if (m == MAP_FAILED) {
      mem.resize(sz); lseek(in, 0, SEEK_SET); size_t g = 0;
      while (g < sz) { ssize_t r = read(in, mem.data() + g, sz - g); if (r <= 0) break; g += r; }
      if (g < sz) FAIL("Read error");
      base = mem.data();
    } else base = (const uint8_t*)m;
    string info;
    try {
      Img im = decode(base, sz);
      convertToDisplayP3(im);
      info = encode(im, out);
    }
    catch (...) { if (m != MAP_FAILED) munmap(m, sz); throw; }
    if (m != MAP_FAILED) munmap(m, sz);
    return env->NewStringUTF(info.c_str());
  } catch (exception& e) { env->ThrowNew(env->FindClass("java/lang/RuntimeException"), e.what()); return nullptr; }
}
