#include <M5Unified.h>
#include <esp32-hal-gpio.h>

#define P9813_DATA   32
#define P9813_CLOCK  33
#define NUM_LEDS     4

// ─── P9813 制御 (bit-bang) ──────────────────────────────────────────

static void p9813_clk(void) {
  digitalWrite(P9813_CLOCK, LOW);
  digitalWrite(P9813_CLOCK, HIGH);
}

static void p9813_send_byte(uint8_t b) {
  for (int i = 0; i < 8; i++) {
    digitalWrite(P9813_DATA, (b & 0x80) ? HIGH : LOW);
    p9813_clk();
    b <<= 1;
  }
}

static void p9813_send_color(uint8_t r, uint8_t g, uint8_t b) {
  uint8_t prefix = 0xC0;
  if (!(b & 0x80)) prefix |= 0x20;
  if (!(b & 0x40)) prefix |= 0x10;
  if (!(g & 0x80)) prefix |= 0x08;
  if (!(g & 0x40)) prefix |= 0x04;
  if (!(r & 0x80)) prefix |= 0x02;
  if (!(r & 0x40)) prefix |= 0x01;
  p9813_send_byte(prefix);
  p9813_send_byte(b);
  p9813_send_byte(g);
  p9813_send_byte(r);
}

static void p9813_show(const uint8_t colors[NUM_LEDS][3]) {
  for (int i = 0; i < 4; i++) p9813_send_byte(0x00);
  for (int i = 0; i < NUM_LEDS; i++) {
    p9813_send_color(colors[i][0], colors[i][1], colors[i][2]);
  }
  for (int i = 0; i < 4; i++) p9813_send_byte(0x00);
}

static void p9813_fill(uint8_t r, uint8_t g, uint8_t b) {
  uint8_t c[NUM_LEDS][3];
  for (int i = 0; i < NUM_LEDS; i++) { c[i][0] = r; c[i][1] = g; c[i][2] = b; }
  p9813_show(c);
}

// ─── HSV → RGB ─────────────────────────────────────────────────────

static void hsv2rgb(uint16_t hue, uint8_t sat, uint8_t val,
                    uint8_t *r, uint8_t *g, uint8_t *b) {
  uint8_t region = (hue % 360) / 60;
  uint8_t rem = ((hue % 360) * 256 / 60) % 256;
  uint8_t p = (uint32_t)val * (255 - sat) / 255;
  uint8_t q = (uint32_t)val * (255 - ((uint32_t)sat * rem / 256)) / 255;
  uint8_t t = (uint32_t)val * (255 - ((uint32_t)sat * (255 - rem) / 256)) / 255;
  switch (region) {
    case 0: *r=val; *g=t;   *b=p; break;
    case 1: *r=q;   *g=val; *b=p; break;
    case 2: *r=p;   *g=val; *b=t; break;
    case 3: *r=p;   *g=q;   *b=val; break;
    case 4: *r=t;   *g=p;   *b=val; break;
    default:*r=val; *g=p;   *b=q; break;
  }
}

// ─── 状態 ───────────────────────────────────────────────────────────

static const uint8_t palette[][3] = {
  {255, 0,   0  },  // Red
  {0,   255, 0  },  // Green
  {0,   0,   255},  // Blue
  {255, 255, 0  },  // Yellow
  {0,   255, 255},  // Cyan
  {255, 0,   255},  // Magenta
  {255, 255, 255},  // White
  {0,   0,   0   },  // Off
};
static const char *color_names[] = {
  "Red", "Green", "Blue", "Yellow", "Cyan", "Magenta", "White", "Off",
};
static const int NUM_COLORS = sizeof(palette) / sizeof(palette[0]);

static const char *effect_names[] = {
  "Solid", "Rainbow", "Chaser", "Police",
};
static const int NUM_EFFECTS = sizeof(effect_names) / sizeof(effect_names[0]);

static int color_idx = 0;
static int effect_idx = 0;
static int anim_frame = 0;

// ─── エフェクト描画 ─────────────────────────────────────────────────

static void render_effect(void) {
  uint8_t colors[NUM_LEDS][3];
  uint8_t r = palette[color_idx][0];
  uint8_t g = palette[color_idx][1];
  uint8_t b = palette[color_idx][2];

  switch (effect_idx) {
    case 0: // Solid
      p9813_fill(r, g, b);
      return;

    case 1: // Rainbow
      for (int i = 0; i < NUM_LEDS; i++) {
        uint16_t hue = (anim_frame * 2 + i * 30) % 360;
        hsv2rgb(hue, 255, 128, &colors[i][0], &colors[i][1], &colors[i][2]);
      }
      p9813_show(colors);
      return;

    case 2: { // Chaser
      static const uint8_t chase[][3] = {
        {255,0,0}, {0,255,0}, {0,0,255}, {255,255,0},
      };
      for (int i = 0; i < NUM_LEDS; i++) {
        int idx = (i + anim_frame / 6) % 4;
        colors[i][0] = chase[idx][0];
        colors[i][1] = chase[idx][1];
        colors[i][2] = chase[idx][2];
      }
      p9813_show(colors);
      return;
    }

    case 3: { // Police
      for (int i = 0; i < NUM_LEDS; i++) {
        if ((anim_frame / 4) % 2 == 0) {
          colors[i][0] = (i < NUM_LEDS / 2) ? 255 : 0;
          colors[i][1] = 0;
          colors[i][2] = (i < NUM_LEDS / 2) ? 0 : 255;
        } else {
          colors[i][0] = (i < NUM_LEDS / 2) ? 0 : 255;
          colors[i][1] = 0;
          colors[i][2] = (i < NUM_LEDS / 2) ? 255 : 0;
        }
      }
      p9813_show(colors);
      return;
    }
  }
}

// ─── バッテリー電圧 → %（3.00V=0%, 4.20V=100% のLiPo特性近似）──

static int voltage_to_percent(int16_t mv) {
  static const struct { int16_t mv; int pct; } table[] = {
    {4200, 100}, {4100, 90},  {4000, 80},  {3900, 65},
    {3800, 50},  {3700, 35},  {3600, 20},  {3450, 10},
    {3300, 5},   {3000, 0},
  };
  if (mv >= table[0].mv) return 100;
  if (mv <= table[9].mv) return 0;
  for (int i = 0; i < 9; i++) {
    if (mv >= table[i+1].mv && mv < table[i].mv) {
      int range_mv = table[i].mv - table[i+1].mv;
      int range_pct = table[i].pct - table[i+1].pct;
      return table[i+1].pct + (mv - table[i+1].mv) * range_pct / range_mv;
    }
  }
  return 0;
}

static int battery_percent = -1;
static m5::Power_Class::is_charging_t battery_charging = m5::Power_Class::charge_unknown;
static int16_t battery_millivolt = -1;

static void draw_battery(void) {
  int16_t mv = M5.Power.getBatteryVoltage();
  auto chg = M5.Power.isCharging();
  int pct = (mv > 0) ? voltage_to_percent(mv) : -1;

  if (pct == battery_percent && chg == battery_charging && mv == battery_millivolt) return;
  battery_percent = pct;
  battery_charging = chg;
  battery_millivolt = mv;

  M5.Lcd.fillRect(0, 56, 180, 16, TFT_BLACK);
  M5.Lcd.setCursor(0, 56);
  M5.Lcd.setTextSize(1);
  if (mv > 0) {
    M5.Lcd.printf("BAT:%3d.%03dV %3d%%", mv / 1000, mv % 1000, pct);
    if (chg == m5::Power_Class::is_charging) M5.Lcd.print(" CHG");
  } else {
    M5.Lcd.print("BAT: USB");
  }
  M5.Lcd.setCursor(182, 56);
  M5.Lcd.printf("A=Clr B=Eff");
}

static void update_display(void) {
  M5.Lcd.fillScreen(TFT_BLACK);
  M5.Lcd.setCursor(0, 8);
  M5.Lcd.setTextSize(2);
  M5.Lcd.printf("Color: %s", color_names[color_idx]);
  M5.Lcd.setCursor(0, 32);
  M5.Lcd.printf("Effect: %s", effect_names[effect_idx]);

  battery_percent = -1;
  draw_battery();
}

// ─── Setup ──────────────────────────────────────────────────────────

void setup() {
  M5.begin();
  M5.Lcd.setRotation(3);
  M5.Lcd.setTextSize(2);
  M5.Lcd.setTextColor(TFT_WHITE, TFT_BLACK);

  gpio_reset_pin((gpio_num_t)P9813_DATA);
  gpio_reset_pin((gpio_num_t)P9813_CLOCK);
  gpio_set_direction((gpio_num_t)P9813_DATA, GPIO_MODE_OUTPUT);
  gpio_set_direction((gpio_num_t)P9813_CLOCK, GPIO_MODE_OUTPUT);
  digitalWrite(P9813_CLOCK, LOW);
  digitalWrite(P9813_DATA, LOW);

  p9813_fill(0, 0, 0);
  update_display();

  Serial.begin(115200);
  Serial.println("M5StickC PLUS2 + Chainable RGB LED");
  Serial.println("BtnA=Color  BtnB=Effect");
}

// ─── Loop ───────────────────────────────────────────────────────────

void loop() {
  M5.update();

  if (M5.BtnA.wasPressed()) {
    color_idx = (color_idx + 1) % NUM_COLORS;
    Serial.printf("Color: %s\n", color_names[color_idx]);
    update_display();
  }

  if (M5.BtnB.wasPressed()) {
    effect_idx = (effect_idx + 1) % NUM_EFFECTS;
    anim_frame = 0;
    Serial.printf("Effect: %s\n", effect_names[effect_idx]);
    update_display();
  }

  render_effect();
  anim_frame++;

  // 約1秒おきにバッテリー情報を更新
  if (anim_frame % 33 == 0) draw_battery();

  delay(30);
}
