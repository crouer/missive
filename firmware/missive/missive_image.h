// missive_image.h — JPEG (flux) -> image 1 bit prête pour l'imprimante.
//
// Le JPEG est décodé bloc par bloc pendant qu'il arrive du réseau : il n'est
// jamais stocké en entier, donc la mémoire utilisée ne dépend pas de son poids.
// L'image est réduite à 384 points de large en gardant ses proportions
// (moyenne des pixels), éclaircie, puis tramée en noir et blanc
// (Atkinson). Rien n'est imprimé tant que tout n'est pas décodé.
//
// C/C++ pur, sans Arduino : testé sur Mac par test/run_tests.sh.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "picojpeg.h"

#define MISSIVE_PRINT_W 384                       // points par ligne
#define MISSIVE_ROW_BYTES (MISSIVE_PRINT_W / 8)   // octets par ligne

// Codes d'erreur (les valeurs 1..99 sont celles de picojpeg ;
// PJPG_UNSUPPORTED_MODE = JPEG progressif, non décodable ici).
enum {
  MIMG_OK = 0,
  MIMG_ERR_NOMEM = 100,   // pas assez de mémoire
  MIMG_ERR_DIMS = 101,    // image vide, minuscule ou démesurée
};

// Lecture du flux : renvoie le nombre d'octets lus (>0), 0 en fin de flux,
// une valeur négative en cas d'erreur.
typedef int (*missive_read_fn)(void* ctx, uint8_t* buf, int maxLen);

struct MissiveBitmap {
  uint8_t* bits;    // rows * MISSIVE_ROW_BYTES octets, bit fort à gauche, 1 = noir. À libérer avec free().
  int rows;         // hauteur imprimée, en lignes de points
  int width;        // largeur réellement occupée par l'image (centrée)
  int srcW, srcH;   // taille du JPEG d'origine
};

struct MissiveReader_ {
  missive_read_fn fn;
  void* ctx;
};

static unsigned char missive_pjpeg_cb_(unsigned char* buf, unsigned char bufSize,
                                       unsigned char* bytesRead, void* data) {
  MissiveReader_* r = (MissiveReader_*)data;
  int n = r->fn(r->ctx, buf, bufSize);
  if (n < 0) {
    *bytesRead = 0;
    return PJPG_STREAM_READ_ERROR;
  }
  *bytesRead = (unsigned char)n;
  return 0;
}

// Tramage d'une ligne de gris (0 = noir, 255 = blanc) vers la ligne de bits.
// Atkinson : chaque point ne transmet que 6/8 de son erreur, sur deux lignes.
// Sur papier thermique, qui fonce, c'est plus clair et plus net que
// Floyd-Steinberg : les blancs restent blancs, les noirs ne s'étalent pas.
// cur/nxt/nxt2 : erreurs (en 1/16) de cette ligne et des deux suivantes,
// taille outW + 4, décalées de 2.
static void missive_dither_row_(const uint8_t* gray, int outW, int xoff, bool leftToRight,
                                int16_t* cur, int16_t* nxt, int16_t* nxt2, uint8_t* rowBits) {
  int x = leftToRight ? 0 : outW - 1;
  const int step = leftToRight ? 1 : -1;
  for (int k = 0; k < outW; k++, x += step) {
    int v = gray[x] * 16 + cur[x + 2];
    bool black = v < 128 * 16;
    int q = (v - (black ? 0 : 255 * 16)) / 8;
    if (black) {
      int px = xoff + x;
      rowBits[px >> 3] |= (uint8_t)(0x80 >> (px & 7));
    }
    cur[x + 2 + step] += (int16_t)q;
    cur[x + 2 + 2 * step] += (int16_t)q;
    nxt[x + 2 - step] += (int16_t)q;
    nxt[x + 2] += (int16_t)q;
    nxt[x + 2 + step] += (int16_t)q;
    nxt2[x + 2] += (int16_t)q;
  }
}

// Décode un JPEG "baseline" lu par `fn` et remplit `out`.
// Renvoie MIMG_OK, ou un code d'erreur (out->bits vaut alors NULL).
static int missive_decode_jpeg(missive_read_fn fn, void* ctx, int maxRows, float gamma,
                               MissiveBitmap* out) {
  const int PW = MISSIVE_PRINT_W;
  out->bits = NULL;
  out->rows = out->width = out->srcW = out->srcH = 0;

  MissiveReader_ reader = {fn, ctx};
  pjpeg_image_info_t info;
  int st = pjpeg_decode_init(&info, missive_pjpeg_cb_, &reader, 0);
  if (st) return st;

  const int W = info.m_width, H = info.m_height;
  const int mw = info.m_MCUWidth, mh = info.m_MCUHeight;
  out->srcW = W;
  out->srcH = H;
  if (W < 8 || H < 8 || maxRows < 8) return MIMG_ERR_DIMS;

  // Taille imprimée : pleine largeur dès que possible (agrandissement x2 au plus),
  // et jamais plus haut que maxRows.
  int outW = (W * 2 >= PW) ? PW : W * 2;
  int outH = (int)(((int64_t)H * outW + W / 2) / W);
  if (outH < 1) outH = 1;
  if (outH > maxRows) {
    outH = maxRows;
    outW = (int)((int64_t)W * maxRows / H);
    if (outW < 1) outW = 1;
    if (outW > PW) outW = PW;
  }
  // Au plus 16x16 pixels source par point imprimé (les sommes tiennent sur 16 bits).
  if (W > outW * 16 || H > outH * 16) return MIMG_ERR_DIMS;
  const int xoff = (PW - outW) / 2;

  // Fenêtre de lignes de sortie couvertes par une rangée de blocs JPEG.
  const int winRows = (int)(((int64_t)mh * outH + H - 1) / H) + 2;

  uint16_t* sum = (uint16_t*)calloc((size_t)winRows * outW, sizeof(uint16_t));
  uint16_t* rowCnt = (uint16_t*)calloc(winRows, sizeof(uint16_t));
  uint16_t* colCnt = (uint16_t*)calloc(outW, sizeof(uint16_t));
  int16_t* err = (int16_t*)calloc((size_t)3 * (outW + 4), sizeof(int16_t));
  uint8_t* gray = (uint8_t*)malloc(outW);
  uint8_t* bits = (uint8_t*)calloc((size_t)outH, MISSIVE_ROW_BYTES);
  int rc = MIMG_OK;

  if (!sum || !rowCnt || !colCnt || !err || !gray || !bits) {
    rc = MIMG_ERR_NOMEM;
  } else {
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) {
      float v = powf(i / 255.0f, 1.0f / (gamma > 0.1f ? gamma : 1.0f)) * 255.0f + 0.5f;
      lut[i] = (uint8_t)(v > 255.0f ? 255 : v);
    }
    // Nombre de colonnes source qui tombent sur chaque colonne imprimée.
    for (int x = 0; x < W; x++) {
      int a = (int)((int64_t)x * outW / W), b = (int)((int64_t)(x + 1) * outW / W);
      if (b == a) b = a + 1;
      for (int d = a; d < b; d++) colCnt[d]++;
    }

    int16_t* errCur = err + 0;
    int16_t* errNxt = err + (outW + 4);
    int16_t* errNxt2 = err + 2 * (outW + 4);
    const bool isGray = (info.m_scanType == PJPG_GRAYSCALE);
    int rowsDone = 0;

    for (int my = 0; my < info.m_MCUSPerCol && rc == MIMG_OK; my++) {
      const int y0 = my * mh;
      const int base = (int)((int64_t)y0 * outH / H);   // == rowsDone
      const int bandRows = (H - y0 < mh) ? (H - y0) : mh;
      int dyA[16], dyB[16];
      for (int r = 0; r < bandRows; r++) {
        int a = (int)((int64_t)(y0 + r) * outH / H), b = (int)((int64_t)(y0 + r + 1) * outH / H);
        if (b == a) b = a + 1;
        dyA[r] = a - base;
        dyB[r] = b - base;
        for (int d = dyA[r]; d < dyB[r]; d++) rowCnt[d]++;
      }

      for (int mx = 0; mx < info.m_MCUSPerRow; mx++) {
        st = pjpeg_decode_mcu();
        if (st) {
          rc = st;
          break;
        }
        const int x0 = mx * mw;
        const int bandCols = (W - x0 < mw) ? (W - x0) : mw;
        int dxA[16], dxB[16];
        for (int c = 0; c < bandCols; c++) {
          int a = (int)((int64_t)(x0 + c) * outW / W), b = (int)((int64_t)(x0 + c + 1) * outW / W);
          if (b == a) b = a + 1;
          dxA[c] = a;
          dxB[c] = b;
        }
        for (int r = 0; r < bandRows; r++) {
          for (int c = 0; c < bandCols; c++) {
            // Les blocs 8x8 d'un MCU sont rangés aux décalages 0, 64, 128, 192.
            const int ofs = (c >> 3) * 64 + (r >> 3) * 128 + (r & 7) * 8 + (c & 7);
            int g;
            if (isGray) {
              g = info.m_pMCUBufR[ofs];
            } else {
              g = (info.m_pMCUBufR[ofs] * 77 + info.m_pMCUBufG[ofs] * 150 + info.m_pMCUBufB[ofs] * 29) >> 8;
            }
            for (int d = dyA[r]; d < dyB[r]; d++) {
              uint16_t* srow = sum + (size_t)d * outW;
              for (int e = dxA[c]; e < dxB[c]; e++) srow[e] += (uint16_t)g;
            }
          }
        }
      }
      if (rc != MIMG_OK) break;

      // Lignes de sortie complètes après cette rangée de blocs.
      const int nextBase = (my + 1 < info.m_MCUSPerCol) ? (int)((int64_t)(y0 + mh) * outH / H) : outH;
      const int emit = nextBase - base;
      for (int i = 0; i < emit; i++) {
        const uint16_t* srow = sum + (size_t)i * outW;
        const int rc_ = rowCnt[i] ? rowCnt[i] : 1;
        for (int x = 0; x < outW; x++) {
          const int n = colCnt[x] * rc_;
          gray[x] = lut[(srow[x] + n / 2) / n];
        }
        const int row = base + i;
        missive_dither_row_(gray, outW, xoff, (row & 1) == 0, errCur, errNxt, errNxt2,
                            bits + (size_t)row * MISSIVE_ROW_BYTES);
        int16_t* t = errCur;
        errCur = errNxt;
        errNxt = errNxt2;
        errNxt2 = t;
        memset(errNxt2, 0, sizeof(int16_t) * (outW + 4));
      }
      rowsDone = nextBase;
      // Décale la fenêtre : la ligne à cheval sur deux rangées repasse en tête.
      const int keep = winRows - emit;
      if (emit > 0 && keep > 0) {
        memmove(sum, sum + (size_t)emit * outW, (size_t)keep * outW * sizeof(uint16_t));
        memmove(rowCnt, rowCnt + emit, (size_t)keep * sizeof(uint16_t));
      }
      if (emit > 0) {
        const int from = keep > 0 ? keep : 0;
        memset(sum + (size_t)from * outW, 0, (size_t)(winRows - from) * outW * sizeof(uint16_t));
        memset(rowCnt + from, 0, (size_t)(winRows - from) * sizeof(uint16_t));
      }
    }
    if (rc == MIMG_OK && rowsDone != outH) rc = PJPG_DECODE_ERROR;
  }

  free(sum);
  free(rowCnt);
  free(colCnt);
  free(err);
  free(gray);
  if (rc != MIMG_OK) {
    free(bits);
    return rc;
  }
  out->bits = bits;
  out->rows = outH;
  out->width = outW;
  return MIMG_OK;
}
