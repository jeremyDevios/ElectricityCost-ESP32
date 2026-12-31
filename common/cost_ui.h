// Interface de l'écran 1,47" (172x320) : jauge du jour, total du mois, courbe des 4 derniers jours.
//
// Tout redessiner puis tout renvoyer à l'écran coûte cher sur l'ESP32-C6 (pas de FPU, chaque pixel
// passe par une fonction virtuelle). L'interface garde donc l'image précédente et ne redessine que
// les zones qui ont changé ; tick() indique s'il y a quelque chose de nouveau à afficher.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "esphome/components/display/display.h"
#include "esphome/core/color.h"

namespace cost_ui {

using esphome::Color;
using esphome::display::BaseFont;
using esphome::display::Display;
using esphome::display::TextAlign;

// ===================== Réglages =====================

// Paliers du coût de la journée, en euros, et valeur où la jauge est pleine.
static const float LEVELS[3] = {1.0f, 3.0f, 5.0f};
static const float GAUGE_MAX = 7.0f;

// Une couleur par palier : bleu, vert, orange, rouge.
static const Color LEVEL_COLORS[4] = {Color(45, 140, 255), Color(40, 205, 95), Color(255, 145, 20),
                                      Color(255, 55, 50)};

static const Color COLOR_TEXT(255, 255, 255);
static const Color COLOR_MUTED(150, 154, 165);
static const Color COLOR_AXIS(52, 55, 64);
static const Color COLOR_CURVE(255, 200, 50);

// Durées, en millisecondes.
static const uint32_t TRANSITION_MS = 900;  // compteurs, jauge et courbe
static const uint32_t REVEAL_MS = 1200;     // tracé de la courbe au démarrage
static const uint32_t PULSE_MS = 2400;      // pulsation du point du jour
static const uint32_t FRAME_MS = 66;        // cadence pendant une transition
static const uint32_t IDLE_FRAME_MS = 100;  // cadence au repos (pulsation seule)

// ===================== Disposition =====================

static const int TITLE_Y = 16;
static const int GAUGE_X = 86, GAUGE_Y = 108;
static const int GAUGE_R_OUT = 66, GAUGE_R_IN = 57;
static const int MONTH_LABEL_Y = 177, MONTH_Y = 193;
static const int CHART_X0 = 24, CHART_X1 = 148;
static const int CHART_BASE = 283, CHART_HEIGHT = 36, CHART_FLOOR = 6;
static const int CHART_LABEL_Y = 289;

static const int CHART_COLS = CHART_X1 - CHART_X0 + 1;
static const int CHART_TOP = CHART_BASE - CHART_FLOOR - CHART_HEIGHT - 11;
static const int CHART_BOTTOM = CHART_BASE + 5;
static const int PULSE_R = 10;
static const int ARC = 27000;  // ouverture de la jauge, en centièmes de degré

// ===================== Outils =====================

inline Color mix(Color a, Color b, int alpha) {  // alpha : 0 = a, 255 = b
  alpha = std::max(0, std::min(255, alpha));
  return Color(a.r + (b.r - a.r) * alpha / 255, a.g + (b.g - a.g) * alpha / 255, a.b + (b.b - a.b) * alpha / 255);
}

inline int coverage(float d) { return d <= 0 ? 0 : d >= 1 ? 255 : (int) (d * 255); }

inline int level_of(float euros) {
  int level = 0;
  while (level < 3 && euros > LEVELS[level])
    level++;
  return level;
}

inline float ease_out(float t) {
  t = 1 - t;
  return 1 - t * t * t;
}

// Home Assistant envoie NaN quand un capteur est indisponible.
inline bool same(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

// Au-delà de 100 €, short_form retire les centimes pour rester dans la place disponible.
inline void format_euros(char *buf, size_t size, float v, bool short_form = true) {
  if (std::isnan(v)) {
    snprintf(buf, size, "--,--");
    return;
  }
  snprintf(buf, size, short_form && std::fabs(v) >= 99.995f ? "%.0f" : "%.2f", v);
  for (char *c = buf; *c; c++) {
    if (*c == '.')
      *c = ',';
  }
}

// Valeur qui glisse vers sa cible au lieu de sauter.
struct Tween {
  float from{NAN}, to{NAN}, value{NAN};
  uint32_t start{0};

  void set(float target, uint32_t now) {
    if (same(target, this->to))
      return;
    this->from = std::isnan(this->value) ? 0 : this->value;
    this->to = target;
    this->start = now;
  }
  bool step(uint32_t now) {  // vrai tant que la valeur bouge
    if (same(this->value, this->to))
      return false;
    uint32_t elapsed = now - this->start;
    if (std::isnan(this->to) || elapsed >= TRANSITION_MS)
      this->value = this->to;
    else
      this->value = this->from + (this->to - this->from) * ease_out((float) elapsed / TRANSITION_MS);
    return true;
  }
};

// ===================== Interface =====================

class CostUI {
 public:
  // À appeler à chaque tour de boucle ; vrai s'il faut rafraîchir l'écran.
  bool tick(uint32_t now, float day, float month, float day_3, float day_2, float day_1) {
    if (this->started_ && now - this->last_frame_ < this->frame_ms_)
      return false;
    this->started_ = true;
    this->last_frame_ = now;
    this->now_ = now;

    const float history[4] = {day_3, day_2, day_1, day};
    this->day_.set(day, now);
    this->month_.set(month, now);
    bool moving = this->day_.step(now);
    moving |= this->month_.step(now);
    for (int i = 0; i < 4; i++) {
      this->history_[i].set(history[i], now);
      if (this->history_[i].step(now))
        this->chart_dirty_ = moving = true;
    }

    // Le tracé de la courbe part de la première valeur reçue.
    if (this->reveal_ < CHART_COLS && this->count_points_() > 0) {
      if (!this->revealing_) {
        this->revealing_ = true;
        this->reveal_start_ = now;
      }
      uint32_t elapsed = now - this->reveal_start_;
      this->reveal_ = elapsed >= REVEAL_MS ? CHART_COLS : (int) (CHART_COLS * ease_out((float) elapsed / REVEAL_MS));
      this->chart_dirty_ = moving = true;
    }

    // Changement de palier : la couleur passe en fondu de l'une à l'autre.
    if (!std::isnan(this->day_.value)) {
      int level = level_of(this->day_.value);
      if (level != this->level_) {
        this->color_from_ = this->level_ < 0 ? LEVEL_COLORS[level] : this->color_;
        this->level_ = level;
        this->color_start_ = now;
        this->color_fading_ = true;
      }
      if (this->color_fading_) {
        uint32_t elapsed = now - this->color_start_;
        this->color_fading_ = elapsed < 400;
        this->color_ = mix(this->color_from_, LEVEL_COLORS[level], this->color_fading_ ? elapsed * 255 / 400 : 255);
        this->gauge_dirty_ = moving = true;
      }
    }

    bool waiting = std::isnan(this->day_.value);
    this->frame_ms_ = moving || waiting ? FRAME_MS : IDLE_FRAME_MS;
    return moving || waiting || !this->drawn_ || !std::isnan(this->history_[3].value);
  }

  void draw(Display &it, const char *title, const char *month_label, BaseFont *font_title, BaseFont *font_large,
            BaseFont *font_medium, BaseFont *font_small) {
    if (!this->drawn_) {
      it.fill(Color::BLACK);
      it.print(GAUGE_X, TITLE_Y, font_title, COLOR_TEXT, TextAlign::TOP_CENTER, title);
      it.print(GAUGE_X, MONTH_LABEL_Y, font_small, COLOR_MUTED, TextAlign::TOP_CENTER, month_label);
      this->build_gauge_();
    }
    this->draw_gauge_(it);

    char buf[20];
    format_euros(buf, 16, this->day_.value);
    if (strcmp(buf, this->day_text_) != 0) {
      strcpy(this->day_text_, buf);
      this->clear_(it, GAUGE_X, GAUGE_Y, this->day_width_, font_large);
      it.print(GAUGE_X, GAUGE_Y, font_large, COLOR_TEXT, TextAlign::CENTER, buf);
      this->day_width_ = this->width_(font_large, buf);
    }

    format_euros(buf, 16, this->month_.value, false);
    strcat(buf, " €");
    if (strcmp(buf, this->month_text_) != 0) {
      strcpy(this->month_text_, buf);
      int height = this->height_(font_medium);
      this->clear_(it, GAUGE_X, MONTH_Y + height / 2, this->month_width_, font_medium);
      it.print(GAUGE_X, MONTH_Y, font_medium, COLOR_TEXT, TextAlign::TOP_CENTER, buf);
      this->month_width_ = this->width_(font_medium, buf);
    }

    if (this->chart_dirty_ || !this->drawn_) {
      this->build_curve_();
      this->draw_chart_(it, CHART_X0 - PULSE_R, CHART_X1 + PULSE_R, CHART_TOP, CHART_BOTTOM);
      this->chart_dirty_ = false;
    } else if (this->today_visible_()) {
      // Au repos, seul le carré autour du point du jour est redessiné.
      int y = this->curve_y_[CHART_COLS - 1] / 256;
      this->draw_chart_(it, CHART_X1 - PULSE_R, CHART_X1 + PULSE_R, std::max(CHART_TOP, y - PULSE_R),
                        std::min(CHART_BOTTOM, y + PULSE_R + 1));
    }

    this->draw_chart_labels_(it, font_small);

    if (this->bolt_color_ != this->accent_()) {
      this->bolt_color_ = this->accent_();
      this->draw_bolt_(it, GAUGE_X, GAUGE_Y - 36, this->bolt_color_);
      it.print(GAUGE_X, GAUGE_Y + 39, font_title, this->bolt_color_, TextAlign::CENTER, "€");
    }
    this->drawn_ = true;
  }

 protected:
  struct GaugePixel {
    int16_t angle;  // depuis le début de la jauge, en centièmes de degré
    uint8_t x, y;   // depuis le coin du carré qui contient la jauge
    uint8_t alpha;
  };

  Color accent_() const { return std::isnan(this->day_.value) ? COLOR_MUTED : this->color_; }

  // ---------- Texte ----------

  static int width_(BaseFont *font, const char *text) {
    int width, x_offset, baseline, height;
    font->measure(text, &width, &x_offset, &baseline, &height);
    return width;
  }
  static int height_(BaseFont *font) {
    int width, x_offset, baseline, height;
    font->measure("0", &width, &x_offset, &baseline, &height);
    return height;
  }
  static void clear_(Display &it, int cx, int cy, int width, BaseFont *font) {
    if (width == 0)
      return;
    int height = height_(font);
    it.filled_rectangle(cx - width / 2 - 2, cy - height / 2, width + 5, height, Color::BLACK);
  }

  // ---------- Jauge ----------

  static void gauge_point_(int angle, float *x, float *y) {
    float a = (135.0f + angle / 100.0f) * (float) M_PI / 180.0f;
    const float r = (GAUGE_R_OUT + GAUGE_R_IN) / 2.0f;
    *x = GAUGE_R_OUT + r * cosf(a);
    *y = GAUGE_R_OUT + r * sinf(a);
  }

  static int gauge_angle_(float euros) {
    if (std::isnan(euros))
      return 0;
    return (int) (std::max(0.0f, std::min(1.0f, euros / GAUGE_MAX)) * ARC);
  }

  static int cap_(int x, int y, float cx, float cy) {
    const float r = (GAUGE_R_OUT - GAUGE_R_IN) / 2.0f;
    return coverage(r + 0.5f - sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)));
  }

  // Angle et opacité de chaque pixel de l'anneau, calculés une seule fois (environ 17 Ko).
  void build_gauge_() {
    float x0, y0, x1, y1;
    gauge_point_(0, &x0, &y0);
    gauge_point_(ARC, &x1, &y1);
    this->gauge_.reserve(2900);
    for (int y = 0; y <= 2 * GAUGE_R_OUT; y++) {
      for (int x = 0; x <= 2 * GAUGE_R_OUT; x++) {
        int dx = x - GAUGE_R_OUT, dy = y - GAUGE_R_OUT;
        int d2 = dx * dx + dy * dy;
        if (d2 > (GAUGE_R_OUT + 1) * (GAUGE_R_OUT + 1) || d2 < (GAUGE_R_IN - 1) * (GAUGE_R_IN - 1))
          continue;
        float d = sqrtf(d2);
        float degrees = atan2f(dy, dx) * 180.0f / (float) M_PI - 135.0f;
        if (degrees < -45.0f)  // coupure au milieu de l'ouverture, en bas
          degrees += 360.0f;
        int angle = (int) (degrees * 100);
        int alpha;
        if (angle < 0)
          alpha = cap_(x, y, x0, y0);
        else if (angle > ARC)
          alpha = cap_(x, y, x1, y1);
        else
          alpha = std::min(coverage(GAUGE_R_OUT + 0.5f - d), coverage(d - GAUGE_R_IN + 0.5f));
        if (alpha > 0)
          this->gauge_.push_back({(int16_t) angle, (uint8_t) x, (uint8_t) y, (uint8_t) alpha});
      }
    }
  }

  void draw_gauge_(Display &it) {
    const bool waiting = std::isnan(this->day_.value);
    int end = gauge_angle_(this->day_.value);
    int from = -3000, to = ARC + 3000;
    if (waiting) {
      this->gauge_end_ = -1;
    } else {
      // Seule la portion balayée depuis l'image précédente est redessinée.
      if (this->gauge_end_ >= 0 && !this->gauge_dirty_) {
        if (end == this->gauge_end_)
          return;
        from = std::min(end, this->gauge_end_) - 600;
        to = std::max(end, this->gauge_end_) + 600;
      }
      this->gauge_end_ = end;
      this->gauge_dirty_ = false;
    }

    float tip_x, tip_y;
    gauge_point_(end, &tip_x, &tip_y);
    int comet = (int) (this->now_ % 1600) * (ARC + 9000) / 1600;
    for (const auto &p : this->gauge_) {
      if (p.angle < from || p.angle > to)
        continue;
      Color color;
      if (waiting) {
        // En attente de Home Assistant : un reflet parcourt l'anneau.
        int behind = comet - p.angle;
        color = mix(COLOR_AXIS, COLOR_MUTED, behind < 0 || behind > 9000 ? 0 : 255 - behind * 255 / 9000);
      } else {
        color = this->track_color_(p.angle);
        if (end > 0) {
          if (p.angle <= end)
            color = this->color_;
          else if (p.angle < end + 600)
            color = mix(color, this->color_, cap_(p.x, p.y, tip_x, tip_y));
        }
      }
      it.draw_pixel_at(GAUGE_X - GAUGE_R_OUT + p.x, GAUGE_Y - GAUGE_R_OUT + p.y, mix(Color::BLACK, color, p.alpha));
    }
  }

  // Fond de la jauge : chaque palier garde sa couleur, très assombrie, avec un fin espace entre deux.
  static Color track_color_(int angle) {
    int level = 0;
    for (float limit : LEVELS) {
      int a = gauge_angle_(limit);
      if (std::abs(angle - a) < 90)
        return Color::BLACK;
      if (angle > a)
        level++;
    }
    return mix(Color::BLACK, LEVEL_COLORS[level], 62);
  }

  // ---------- Éclair ----------

  static void draw_bolt_(Display &it, int cx, int cy, Color tint) {
    static const int8_t PX[6] = {36, 8, 26, 20, 48, 30};
    static const int8_t PY[6] = {0, 42, 42, 76, 32, 32};
    // Coordonnées en quarts de pixel : chaque pixel est échantillonné 16 fois pour lisser les bords.
    for (int y = 0; y < 19; y++) {
      for (int x = 0; x < 14; x++) {
        int hits = 0;
        for (int s = 0; s < 16; s++) {
          int sx = x * 4 + s % 4, sy = y * 4 + s / 4;
          bool inside = false;
          for (int i = 0, j = 5; i < 6; j = i++) {
            if ((PY[i] > sy) != (PY[j] > sy) && sx < (PX[j] - PX[i]) * (sy - PY[i]) / (PY[j] - PY[i]) + PX[i])
              inside = !inside;
          }
          hits += inside;
        }
        if (hits > 0)
          it.draw_pixel_at(cx - 7 + x, cy - 9 + y, mix(Color::BLACK, tint, hits * 255 / 16));
      }
    }
  }

  // ---------- Courbe ----------

  int count_points_() const {
    int n = 0;
    for (const auto &h : this->history_)
      n += !std::isnan(h.value);
    return n;
  }

  bool today_visible_() const { return !std::isnan(this->history_[3].value) && this->reveal_ >= CHART_COLS; }

  static int point_col_(int i) { return i * (CHART_COLS - 1) / 3; }

  // Interpolation cubique monotone : courbe lisse, sans dépasser les valeurs réelles.
  void build_curve_() {
    int cols[4], n = 0;
    float ys[4], slopes[4], tangents[4];
    float max_value = 0.1f;
    for (const auto &h : this->history_) {
      if (!std::isnan(h.value))
        max_value = std::max(max_value, h.value);
    }
    for (int i = 0; i < 4; i++) {
      if (std::isnan(this->history_[i].value))
        continue;
      cols[n] = point_col_(i);
      ys[n++] = CHART_BASE - CHART_FLOOR - std::max(0.0f, this->history_[i].value) / max_value * CHART_HEIGHT;
    }
    this->first_col_ = n ? cols[0] : 0;
    this->last_col_ = n ? cols[n - 1] : -1;
    if (n == 0)
      return;
    for (int i = 0; i + 1 < n; i++)
      slopes[i] = (ys[i + 1] - ys[i]) / (cols[i + 1] - cols[i]);
    for (int i = 0; i < n; i++) {
      if (n == 1)
        tangents[i] = 0;
      else if (i == 0)
        tangents[i] = slopes[0];
      else if (i == n - 1)
        tangents[i] = slopes[n - 2];
      else if (slopes[i - 1] * slopes[i] <= 0)
        tangents[i] = 0;
      else
        tangents[i] = 2 * slopes[i - 1] * slopes[i] / (slopes[i - 1] + slopes[i]);
    }
    this->curve_y_[cols[n - 1]] = (int) (ys[n - 1] * 256);
    for (int i = 0; i + 1 < n; i++) {
      float h = cols[i + 1] - cols[i];
      for (int c = cols[i]; c < cols[i + 1]; c++) {
        float t = (c - cols[i]) / h, u = 1 - t;
        float y = (1 + 2 * t) * u * u * ys[i] + t * u * u * h * tangents[i] + t * t * (3 - 2 * t) * ys[i + 1] -
                  t * t * u * h * tangents[i + 1];
        this->curve_y_[c] = (int) (y * 256);
      }
    }
  }

  void draw_chart_(Display &it, int x0, int x1, int y0, int y1) {
    const int last = std::min(this->last_col_, this->reveal_ - 1);
    const bool today = this->today_visible_();
    const float pulse = (float) (this->now_ % PULSE_MS) / PULSE_MS;
    const float ring = 4.0f + ease_out(pulse) * (PULSE_R - 4.5f);
    const int ring_alpha = (int) ((1 - pulse) * 200);

    for (int x = x0; x <= x1; x++) {
      const int col = x - CHART_X0;
      const bool on_curve = col >= this->first_col_ && col <= last;
      int curve = 0, thickness = 0;
      if (on_curve) {
        // Épaisseur verticale corrigée de la pente, pour un trait régulier.
        curve = this->curve_y_[col];
        int next = col < this->last_col_ ? this->curve_y_[col + 1] : curve;
        int prev = col > this->first_col_ ? this->curve_y_[col - 1] : curve;
        float slope = (next - prev) / 512.0f;
        thickness = (int) (320 * sqrtf(1 + slope * slope));
      }
      // Point (jour) le plus proche de cette colonne.
      int point = -1;
      for (int i = 0; i < 4; i++) {
        if (std::abs(col - point_col_(i)) <= PULSE_R && !std::isnan(this->history_[i].value) && point_col_(i) <= last)
          point = i;
      }
      for (int y = y0; y <= y1; y++) {
        Color color = Color::BLACK;
        if (y == CHART_BASE && col >= 0 && col < CHART_COLS)
          color = COLOR_AXIS;
        if (on_curve) {
          int d = y * 256 - curve;
          if (d > 0 && y < CHART_BASE)
            color = mix(color, COLOR_CURVE, 95 * (CHART_BASE - y) / (CHART_FLOOR + CHART_HEIGHT));
          int alpha = std::min(255, thickness + 128 - std::abs(d));
          if (alpha > 0)
            color = mix(color, COLOR_CURVE, alpha);
        }
        if (point >= 0) {
          int dx = col - point_col_(point);
          float dy = y - this->curve_y_[point_col_(point)] / 256.0f;
          if (std::fabs(dy) <= PULSE_R + 1) {
            float d = sqrtf(dx * dx + dy * dy);
            if (point < 3) {
              color = mix(color, COLOR_CURVE, coverage(3.0f - d));
            } else if (today) {
              color = mix(color, this->accent_(), coverage(1.5f - std::fabs(d - ring)) * ring_alpha / 255);
              color = mix(color, Color::BLACK, coverage(5.5f - d));
              color = mix(color, this->accent_(), coverage(4.0f - d));
            }
          }
        }
        it.draw_pixel_at(x, y, color);
      }
    }
  }

  void draw_chart_labels_(Display &it, BaseFont *font) {
    char buf[16];
    for (int i = 0; i < 4; i++) {
      // Valeur finale, pas l'intermédiaire : quatre compteurs qui défilent seraient illisibles.
      format_euros(buf, sizeof(buf), this->history_[i].to);
      Color color = i == 3 ? this->accent_() : COLOR_MUTED;
      if (strcmp(buf, this->labels_[i]) == 0 && color == this->label_colors_[i])
        continue;
      strcpy(this->labels_[i], buf);
      this->label_colors_[i] = color;
      int x = CHART_X0 + point_col_(i);
      int height = this->height_(font);
      this->clear_(it, x, CHART_LABEL_Y + height / 2, this->label_widths_[i], font);
      it.print(x, CHART_LABEL_Y, font, color, TextAlign::TOP_CENTER, buf);
      this->label_widths_[i] = this->width_(font, buf);
    }
  }

  Tween day_, month_, history_[4];

  bool started_{false}, drawn_{false};
  uint32_t now_{0}, last_frame_{0}, frame_ms_{FRAME_MS};

  int level_{-1};
  Color color_, color_from_;
  uint32_t color_start_{0};
  bool color_fading_{false};

  std::vector<GaugePixel> gauge_;
  int gauge_end_{-1};
  bool gauge_dirty_{true};
  Color bolt_color_{Color::BLACK};

  bool chart_dirty_{true}, revealing_{false};
  int reveal_{0};
  uint32_t reveal_start_{0};
  int32_t curve_y_[CHART_COLS]{};  // ordonnée de la courbe par colonne, en 1/256 de pixel
  int first_col_{0}, last_col_{-1};

  char day_text_[16]{}, month_text_[20]{}, labels_[4][16]{};
  int day_width_{0}, month_width_{0}, label_widths_[4]{};
  Color label_colors_[4];
};

inline CostUI ui;

}  // namespace cost_ui
