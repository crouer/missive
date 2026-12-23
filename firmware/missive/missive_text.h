// missive_text.h — texte UTF-8 (Telegram) -> octets pour l'imprimante, et
// retour à la ligne par mots. C++ pur, sans Arduino : testé sur Mac par
// test/run_tests.sh.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

namespace missive {

// Lit le prochain caractère Unicode d'une chaîne UTF-8. U+FFFD si invalide.
inline uint32_t utf8Next(const unsigned char*& p, const unsigned char* end) {
  uint32_t c = *p++;
  if (c < 0x80) return c;
  int extra;
  uint32_t cp;
  if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1F; }
  else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; }
  else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; }
  else return 0xFFFD;
  while (extra--) {
    if (p >= end || (*p & 0xC0) != 0x80) return 0xFFFD;
    cp = (cp << 6) | (*p++ & 0x3F);
  }
  return cp;
}

// Façons d'écrire les accents, selon l'alphabet de l'imprimante.
enum Encoding {
  ENC_ASCII = 0,    // sans accents : é -> e
  ENC_CP437 = 1,    // pages 437, 850, 863 (mêmes octets pour les minuscules)
  ENC_LATIN1 = 2,   // page Windows-1252 / Latin-1
  ENC_GB2312 = 3,   // mode chinois : lettres pinyin (à é è ê ù ü...), 2 octets chacune
  ENC_FRANCE = 4,   // jeu international France : é è à ç ù à la place de { } @ \ |
};

struct ByteMap { uint32_t cp; const char* bytes; };

static const ByteMap kGb2312[] = {
  {0xE0, "\xA8\xA4"}, {0xE1, "\xA8\xA2"}, {0xE8, "\xA8\xA8"}, {0xE9, "\xA8\xA6"}, {0xEA, "\xA8\xBA"},
  {0xEC, "\xA8\xAC"}, {0xED, "\xA8\xAA"}, {0xF2, "\xA8\xB0"}, {0xF3, "\xA8\xAE"}, {0xF9, "\xA8\xB4"},
  {0xFA, "\xA8\xB2"}, {0xFC, "\xA8\xB9"}, {0xB0, "\xA1\xE3"},
};

// Jeu France (ESC R 1) : ces caractères ASCII deviennent des accents...
static const ByteMap kFrance[] = {
  {0xE0, "@"}, {0xE7, "\\"}, {0xE9, "{"}, {0xF9, "|"}, {0xE8, "}"}, {0xB0, "["}, {0xA7, "]"},
};
// ... donc les vrais caractères ASCII correspondants sont remplacés.
static const ByteMap kFranceAscii[] = {
  {'@', "(at)"}, {'[', "("}, {']', ")"}, {'{', "("}, {'}', ")"}, {'|', "/"}, {'\\', "/"}, {'~', "-"},
};

inline const char* findBytes(const ByteMap* table, size_t n, uint32_t cp) {
  for (size_t k = 0; k < n; k++) if (table[k].cp == cp) return table[k].bytes;
  return nullptr;
}
#define MISSIVE_FIND(table, cp) findBytes(table, sizeof(table) / sizeof(table[0]), cp)

// cp437 = octet dans la page de code 437 de l'imprimante (0 = absent),
// ascii = repli quand les accents sont désactivés ou absents de la CP437.
struct CharMap { uint32_t cp; uint8_t cp437; const char* ascii; };

static const CharMap kCharMap[] = {
  // minuscules
  {0xE0, 0x85, "a"}, {0xE1, 0xA0, "a"}, {0xE2, 0x83, "a"}, {0xE3, 0, "a"}, {0xE4, 0x84, "a"}, {0xE5, 0x86, "a"},
  {0xE6, 0x91, "ae"}, {0xE7, 0x87, "c"},
  {0xE8, 0x8A, "e"}, {0xE9, 0x82, "e"}, {0xEA, 0x88, "e"}, {0xEB, 0x89, "e"},
  {0xEC, 0x8D, "i"}, {0xED, 0xA1, "i"}, {0xEE, 0x8C, "i"}, {0xEF, 0x8B, "i"},
  {0xF1, 0xA4, "n"},
  {0xF2, 0x95, "o"}, {0xF3, 0xA2, "o"}, {0xF4, 0x93, "o"}, {0xF5, 0, "o"}, {0xF6, 0x94, "o"}, {0xF8, 0, "o"},
  {0xF9, 0x97, "u"}, {0xFA, 0xA3, "u"}, {0xFB, 0x96, "u"}, {0xFC, 0x81, "u"},
  {0xFD, 0, "y"}, {0xFF, 0x98, "y"},
  // majuscules (la CP437 n'a que É Ç Ä Å Æ Ñ Ö Ü)
  {0xC0, 0, "A"}, {0xC1, 0, "A"}, {0xC2, 0, "A"}, {0xC3, 0, "A"}, {0xC4, 0x8E, "A"}, {0xC5, 0x8F, "A"},
  {0xC6, 0x92, "AE"}, {0xC7, 0x80, "C"},
  {0xC8, 0, "E"}, {0xC9, 0x90, "E"}, {0xCA, 0, "E"}, {0xCB, 0, "E"},
  {0xCC, 0, "I"}, {0xCD, 0, "I"}, {0xCE, 0, "I"}, {0xCF, 0, "I"},
  {0xD1, 0xA5, "N"},
  {0xD2, 0, "O"}, {0xD3, 0, "O"}, {0xD4, 0, "O"}, {0xD5, 0, "O"}, {0xD6, 0x99, "O"}, {0xD8, 0, "O"},
  {0xD9, 0, "U"}, {0xDA, 0, "U"}, {0xDB, 0, "U"}, {0xDC, 0x9A, "U"}, {0xDD, 0, "Y"},
  {0xDF, 0xE1, "ss"}, {0x152, 0, "OE"}, {0x153, 0, "oe"}, {0x178, 0, "Y"},
  // ponctuation et symboles
  {0xA0, 0, " "}, {0xA1, 0xAD, "!"}, {0xA3, 0x9C, "GBP"}, {0xA7, 0, "S"}, {0xA9, 0, "(c)"},
  {0xAB, 0xAE, "\""}, {0xBB, 0xAF, "\""}, {0xB0, 0xF8, "o"}, {0xB1, 0xF1, "+/-"}, {0xB2, 0xFD, "2"},
  {0xB5, 0xE6, "u"}, {0xB7, 0xFA, "."}, {0xBC, 0xAC, "1/4"}, {0xBD, 0xAB, "1/2"}, {0xBF, 0xA8, "?"},
  {0xD7, 0, "x"}, {0xF7, 0xF6, "/"},
  {0x2018, 0, "'"}, {0x2019, 0, "'"}, {0x201A, 0, "'"}, {0x2032, 0, "'"},
  {0x201C, 0, "\""}, {0x201D, 0, "\""}, {0x201E, 0, "\""}, {0x2033, 0, "\""},
  {0x2010, 0, "-"}, {0x2011, 0, "-"}, {0x2012, 0, "-"}, {0x2013, 0, "-"}, {0x2014, 0, "-"}, {0x2015, 0, "-"},
  {0x2212, 0, "-"}, {0x2022, 0, "*"}, {0x2026, 0, "..."}, {0x20AC, 0, "EUR"}, {0x2122, 0, "TM"},
  {0x2190, 0, "<-"}, {0x2192, 0, "->"}, {0x2605, 0, "*"}, {0x2606, 0, "*"}, {0x2728, 0, "*"},
  // quelques émojis courants, rendus en ASCII
  {0x2665, 0, "<3"}, {0x2661, 0, "<3"}, {0x2764, 0, "<3"}, {0x2763, 0, "<3"},
  {0x1F5A4, 0, "<3"}, {0x1F90D, 0, "<3"}, {0x1F90E, 0, "<3"}, {0x1F9E1, 0, "<3"},
  {0x1F60D, 0, "<3"}, {0x1F970, 0, "<3"},
  {0x1F48B, 0, ":*"}, {0x1F617, 0, ":*"}, {0x1F618, 0, ":*"}, {0x1F619, 0, ":*"}, {0x1F61A, 0, ":*"},
  {0x263A, 0, ":)"}, {0x1F600, 0, ":)"}, {0x1F603, 0, ":)"}, {0x1F604, 0, ":)"}, {0x1F60A, 0, ":)"},
  {0x1F642, 0, ":)"}, {0x1F601, 0, ":D"}, {0x1F602, 0, ":D"}, {0x1F606, 0, ":D"}, {0x1F923, 0, ":D"},
  {0x1F609, 0, ";)"}, {0x1F61B, 0, ":P"}, {0x1F61C, 0, ";P"},
  {0x1F622, 0, ":'("}, {0x1F62D, 0, ":'("}, {0x1F97A, 0, ":'("}, {0x1F614, 0, ":("}, {0x2639, 0, ":("},
};

// Convertit un message Telegram en octets imprimables. Tout caractère de
// contrôle est retiré : un message ne peut pas piloter l'imprimante.
// enc : une valeur de Encoding (false = sans accents, true = page 437).
inline std::string toPrinter(const std::string& in, int enc) {
  std::string out;
  out.reserve(in.size());
  const unsigned char* p = (const unsigned char*)in.data();
  const unsigned char* end = p + in.size();
  while (p < end) {
    uint32_t cp = utf8Next(p, end);
    if (cp == '\n' || cp == 0x2028 || cp == 0x2029) { out += '\n'; continue; }
    if (cp == '\t') { out += "  "; continue; }
    if (cp < 0x20 || cp == 0x7F) continue;
    if (enc == ENC_FRANCE) {
      const char* b = cp < 0x7F ? MISSIVE_FIND(kFranceAscii, cp) : MISSIVE_FIND(kFrance, cp);
      if (b) { out += b; continue; }
    }
    if (cp < 0x7F) { out += (char)cp; continue; }
    if (enc == ENC_GB2312) {
      const char* b = MISSIVE_FIND(kGb2312, cp);
      if (b) { out += b; continue; }
    }
    if (enc == ENC_LATIN1) {
      if (cp >= 0xA1 && cp <= 0xFF && cp != 0xAD) { out += (char)cp; continue; }
      if (cp == 0x153) { out += (char)0x9C; continue; }
      if (cp == 0x152) { out += (char)0x8C; continue; }
    }

    const CharMap* hit = nullptr;
    for (const CharMap& m : kCharMap) {
      if (m.cp == cp) { hit = &m; break; }
    }
    if (hit) {
      if (enc == ENC_CP437 && hit->cp437) out += (char)hit->cp437;
      else out += hit->ascii;
      continue;
    }
    if (cp >= 0x1F493 && cp <= 0x1F49F) { out += "<3"; continue; }                 // coeurs
    if ((cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F || cp == 0x3000) { out += ' '; continue; }
    if (cp >= 0x80 && cp < 0x2000) { out += '?'; continue; }                         // lettre non gérée
    // Tout le reste (autres émojis, modificateurs, variantes...) est ignoré.
  }
  return out;
}

// Coupe un texte déjà converti en lignes d'au plus `cols` caractères, sans
// couper les mots (sauf ceux plus longs qu'une ligne). dbcs : le texte contient
// des caractères de 2 octets (mode chinois), à ne jamais couper en deux.
inline std::vector<std::string> wrap(const std::string& s, size_t cols, bool dbcs = false) {
  std::vector<std::string> lines;
  std::string line;
  bool softBreak = false;   // la ligne courante vient d'un retour automatique
  auto flush = [&](bool soft) {
    while (!line.empty() && line.back() == ' ') line.pop_back();
    lines.push_back(line);
    line.clear();
    softBreak = soft;
  };
  size_t i = 0, n = s.size();
  while (i < n) {
    char c = s[i];
    if (c == '\n') { flush(false); i++; continue; }
    if (c == ' ') {
      if (!(line.empty() && softBreak) && line.size() < cols) line += ' ';
      i++;
      continue;
    }
    size_t j = i;
    while (j < n && s[j] != ' ' && s[j] != '\n') j++;
    size_t len = j - i;
    if (line.size() + len <= cols) {
      line.append(s, i, len);
    } else if (len <= cols) {
      flush(true);
      line.assign(s, i, len);
    } else {
      while (i < j) {
        if (line.size() >= cols) flush(true);
        size_t take = cols - line.size();
        if (take > j - i) take = j - i;
        if (dbcs) {
          size_t k = 0;
          while (k < take) {
            size_t unit = ((unsigned char)s[i + k] >= 0xA1 && i + k + 1 < j) ? 2 : 1;
            if (k + unit > take) break;
            k += unit;
          }
          if (k == 0 && !line.empty()) { flush(true); continue; }
          take = k ? k : take;
        }
        line.append(s, i, take);
        i += take;
      }
    }
    softBreak = false;
    i = j;
  }
  if (!line.empty()) flush(false);
  while (!lines.empty() && lines.back().empty()) lines.pop_back();
  return lines;
}

// "gauche          droite" sur exactement `cols` colonnes.
inline std::string headerLine(const std::string& left, const std::string& right, size_t cols) {
  std::string r = right.size() > cols ? right.substr(0, cols) : right;
  size_t maxLeft = cols > r.size() + 1 ? cols - r.size() - 1 : 0;
  std::string l = left.size() > maxLeft ? left.substr(0, maxLeft) : left;
  return l + std::string(cols - l.size() - r.size(), ' ') + r;
}

}  // namespace missive
