// missive_font.h — texte imprimé comme une image : chaque lettre est dessinée
// point par point avec une police intégrée, donc les accents sont toujours
// justes, quel que soit l'alphabet de l'imprimante.
// C++ pur, sans Arduino : testé sur Mac par test/run_tests.sh.
#pragma once
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>
#include "missive_text.h"

struct MissiveGlyph { uint16_t cp; uint8_t adv; uint32_t off; };   // off : début du dessin dans BITS
struct MissiveFont { const MissiveGlyph* glyphs; int count; const uint8_t* bits; int height; };

#include "missive_font_data.h"

namespace missive {

inline const MissiveGlyph* findGlyph(const MissiveFont& f, char32_t cp) {
  int lo = 0, hi = f.count - 1;   // les lettres sont rangées par code croissant
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (f.glyphs[mid].cp == cp) return &f.glyphs[mid];
    if (f.glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
  }
  return nullptr;
}

inline int glyphWidth(const MissiveFont& f, char32_t cp) {
  const MissiveGlyph* g = findGlyph(f, cp);
  return g ? g->adv : 0;
}

inline int textWidth(const MissiveFont& f, const std::u32string& s) {
  int w = 0;
  for (char32_t c : s) w += glyphWidth(f, c);
  return w;
}

inline std::string utf8Encode(uint32_t cp) {
  std::string s;
  if (cp < 0x80) s += (char)cp;
  else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
  else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
  return s;
}

// Émojis rendus par un symbole de la police (le reste passe par toPrinter : ":)", ":*"...).
inline char32_t emojiSymbol(uint32_t cp) {
  switch (cp) {
    case 0x2764: case 0x2763: case 0x2661: case 0x1F5A4: case 0x1F90D: case 0x1F90E: case 0x1F9E1:
    case 0x1F60D: case 0x1F970: case 0x1F63B:
      return 0x2665;   // ♥
    case 0x1F60A: case 0x1F642: case 0x1F600: case 0x1F603: case 0x1F604: case 0x263A:
      return 0x263A;   // ☺
    case 0x2B50: case 0x1F31F: case 0x2728: case 0x2606:
      return 0x2605;   // ★
  }
  if (cp >= 0x1F493 && cp <= 0x1F49F) return 0x2665;
  return 0;
}

// Message Telegram (UTF-8) -> suite de lettres de la police. Les caractères
// de contrôle sont retirés, les lettres absentes remplacées comme sur
// l'imprimante (œ -> oe, 😘 -> :*), les émojis inconnus ignorés.
inline std::u32string toGlyphs(const std::string& in, const MissiveFont& f) {
  std::u32string out;
  const unsigned char* p = (const unsigned char*)in.data();
  const unsigned char* end = p + in.size();
  while (p < end) {
    uint32_t cp = utf8Next(p, end);
    if (cp == '\n' || cp == 0x2028 || cp == 0x2029) { out += U'\n'; continue; }
    if (cp == '\t') { out += U"  "; continue; }
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)) continue;
    if (cp == 0xA0 || cp == 0x202F || (cp >= 0x2000 && cp <= 0x200A)) { out += U' '; continue; }
    char32_t sym = emojiSymbol(cp);
    if (sym && findGlyph(f, sym)) { out += sym; continue; }
    if (findGlyph(f, cp)) { out += (char32_t)cp; continue; }
    for (unsigned char c : toPrinter(utf8Encode(cp), ENC_ASCII)) out += (char32_t)c;
  }
  return out;
}

// Coupe en lignes d'au plus maxW points de large, sans couper les mots (sauf
// ceux plus larges qu'une ligne). Mêmes règles que wrap() pour les espaces.
inline std::vector<std::u32string> wrapPx(const std::u32string& s, const MissiveFont& f, int maxW) {
  std::vector<std::u32string> lines;
  std::u32string line;
  int lineW = 0;
  bool softBreak = false;
  const int spaceW = glyphWidth(f, U' ');
  auto flush = [&](bool soft) {
    while (!line.empty() && line.back() == U' ') { lineW -= spaceW; line.pop_back(); }
    lines.push_back(line);
    line.clear();
    lineW = 0;
    softBreak = soft;
  };
  size_t i = 0, n = s.size();
  while (i < n) {
    char32_t c = s[i];
    if (c == U'\n') { flush(false); i++; continue; }
    if (c == U' ') {
      if (!(line.empty() && softBreak) && lineW + spaceW <= maxW) { line += U' '; lineW += spaceW; }
      i++;
      continue;
    }
    size_t j = i;
    while (j < n && s[j] != U' ' && s[j] != U'\n') j++;
    std::u32string word = s.substr(i, j - i);
    int ww = textWidth(f, word);
    if (lineW + ww <= maxW) {
      line += word;
      lineW += ww;
    } else if (ww <= maxW) {
      flush(true);
      line = word;
      lineW = ww;
    } else {
      for (char32_t ch : word) {
        int a = glyphWidth(f, ch);
        if (lineW + a > maxW && !line.empty()) flush(true);
        line += ch;
        lineW += a;
      }
    }
    softBreak = false;
    i = j;
  }
  if (!line.empty()) flush(false);
  while (!lines.empty() && lines.back().empty()) lines.pop_back();
  return lines;
}

// Dessine une ligne dans une image 1 bit (rowBytes octets par ligne de
// points, widthPx points de large), coin haut gauche en (x, y).
inline void drawText(const std::u32string& s, const MissiveFont& f, uint8_t* bits, int rowBytes, int widthPx,
                     int rows, int x, int y) {
  for (char32_t c : s) {
    const MissiveGlyph* g = findGlyph(f, c);
    if (!g) continue;
    const int gb = (g->adv + 7) / 8;
    for (int r = 0; r < f.height; r++) {
      const int py = y + r;
      if (py < 0 || py >= rows) continue;
      const uint8_t* src = f.bits + g->off + (size_t)r * gb;
      for (int cx = 0; cx < g->adv; cx++) {
        if (!(src[cx >> 3] & (0x80 >> (cx & 7)))) continue;
        const int px = x + cx;
        if (px >= 0 && px < widthPx) bits[(size_t)py * rowBytes + (px >> 3)] |= (uint8_t)(0x80 >> (px & 7));
      }
    }
    x += g->adv;
  }
}

}  // namespace missive
