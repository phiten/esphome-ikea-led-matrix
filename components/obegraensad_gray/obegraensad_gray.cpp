#include "obegraensad_gray.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <Arduino.h>
#include <SPI.h>
#include <cmath>
#include <cstring>
#include "hal/gpio_ll.h"

namespace esphome {
namespace obegraensad_gray {

static const char *const TAG = "obegraensad_gray";

static portMUX_TYPE plane_mux = portMUX_INITIALIZER_UNLOCKED;

// Base index of the bottom-most LED in each column, top and bottom half
// (wiring of the Obegränsad, same as the obegraensad_panel component).
static const uint8_t LOOKUP_TOP[16] = {254, 14, 253, 13, 250, 10, 249, 9, 246, 6, 245, 5, 242, 2, 241, 1};
static const uint8_t LOOKUP_BOTTOM[16] = {255, 15, 252, 12, 251, 11, 248, 8, 247, 7, 244, 4, 243, 3, 240, 0};

static bool on_alarm(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *arg) {
  static_cast<GrayPanel *>(arg)->on_timer_();
  return false;
}

void GrayPanel::setup() {
  this->init_internal_(PIXELS);
  memset(this->buffer_, 0, PIXELS);

  // Pixel -> chain position. LED index as in obegraensad_panel; that driver
  // shifts index i out as bit (i % 16) * 16 + i / 16 of the stream.
  for (int y = 0; y < HEIGHT; y++) {
    for (int x = 0; x < WIDTH; x++) {
      const uint8_t *lookup = (y > 7) ? LOOKUP_BOTTOM : LOOKUP_TOP;
      int offset = (7 - (y % 8)) * 16;
      int index = (x % 2 == 0) ? lookup[x] - offset : lookup[x] + offset;
      this->chain_pos_[y * WIDTH + x] = (index % 16) * 16 + index / 16;
    }
  }

  // Gamma: perceptual input -> linear on-time. Any lit pixel gets at least
  // the lowest level so dim pixels never vanish.
  const int max_level = (1 << this->bits_) - 1;
  for (int v = 0; v < 256; v++) {
    int level = (int) lroundf(powf(v / 255.0f, this->gamma_) * max_level);
    if (v > 0 && level == 0)
      level = 1;
    this->gamma_lut_[v] = (uint8_t) level;
  }

  pinMode(this->latch_pin_, OUTPUT);
  digitalWrite(this->latch_pin_, LOW);
  SPI.begin(this->clock_pin_, -1, this->data_pin_, -1);
  // Held for the lifetime of the firmware: the interrupt then uses the
  // lock-free write path. Nothing else may use this SPI bus.
  SPI.beginTransaction(SPISettings(this->spi_frequency_, MSBFIRST, SPI_MODE0));

  // Start dark
  SPI.writeBytes(this->planes_[0][0], PLANE_BYTES);
  digitalWrite(this->latch_pin_, HIGH);

  gptimer_config_t cfg = {};
  cfg.clk_src = GPTIMER_CLK_SRC_DEFAULT;
  cfg.direction = GPTIMER_COUNT_UP;
  cfg.resolution_hz = 1000000;  // 1 tick = 1 µs
  if (gptimer_new_timer(&cfg, &this->timer_) != ESP_OK) {
    ESP_LOGE(TAG, "No free hardware timer");
    this->mark_failed();
    return;
  }
  gptimer_event_callbacks_t cbs = {};
  cbs.on_alarm = on_alarm;
  gptimer_register_event_callbacks(this->timer_, &cbs, this);
  gptimer_enable(this->timer_);
  gptimer_alarm_config_t alarm = {};
  alarm.alarm_count = this->unit_us_;
  alarm.reload_count = 0;
  alarm.flags.auto_reload_on_alarm = true;
  gptimer_set_alarm_action(this->timer_, &alarm);
  gptimer_start(this->timer_);
  this->timer_ok_ = true;
}

// Runs in interrupt context. Shift in plane k, latch it, and fire again
// after unit << k, which is how long plane k stays lit.
void GrayPanel::on_timer_() {
  if (this->plane_ == 0 && this->ready_) {
    portENTER_CRITICAL_ISR(&plane_mux);
    if (this->ready_) {
      this->front_ ^= 1;
      this->ready_ = false;
    }
    portEXIT_CRITICAL_ISR(&plane_mux);
  }
  const uint8_t k = this->plane_;

  gpio_ll_set_level(&GPIO, (gpio_num_t) this->latch_pin_, 0);
  SPI.writeBytes(this->planes_[this->front_][k], PLANE_BYTES);
  gpio_ll_set_level(&GPIO, (gpio_num_t) this->latch_pin_, 1);

  gptimer_alarm_config_t alarm = {};
  alarm.alarm_count = this->unit_us_ << k;
  alarm.reload_count = 0;
  alarm.flags.auto_reload_on_alarm = true;
  gptimer_set_alarm_action(this->timer_, &alarm);

  this->plane_ = (k + 1 >= this->bits_) ? 0 : k + 1;
}

uint8_t GrayPanel::value_of_(Color c) {
  uint8_t v = c.r;
  if (c.g > v)
    v = c.g;
  if (c.b > v)
    v = c.b;
  if (c.w > v)
    v = c.w;
  return v;
}

void HOT GrayPanel::draw_absolute_pixel_internal(int x, int y, Color color) {
  if (x < 0 || y < 0 || x >= WIDTH || y >= HEIGHT)
    return;
  this->buffer_[y * WIDTH + x] = value_of_(color);
}

void GrayPanel::fill(Color color) { memset(this->buffer_, value_of_(color), PIXELS); }

void GrayPanel::update() {
  this->do_update_();
  if (this->timer_ok_)
    this->build_planes_();
}

void GrayPanel::build_planes_() {
  // Withdraw a pending frame so the interrupt can't swap while we write.
  portENTER_CRITICAL(&plane_mux);
  this->ready_ = false;
  const uint8_t back = this->front_ ^ 1;
  portEXIT_CRITICAL(&plane_mux);

  uint8_t(*planes)[PLANE_BYTES] = this->planes_[back];
  memset(planes, 0, sizeof(this->planes_[0]));
  for (int i = 0; i < PIXELS; i++) {
    uint8_t level = this->gamma_lut_[this->buffer_[i]];
    if (level == 0)
      continue;
    const uint8_t pos = this->chain_pos_[i];
    const uint8_t byte = pos >> 3, mask = 0x80 >> (pos & 7);
    for (int k = 0; k < this->bits_; k++)
      if (level & (1 << k))
        planes[k][byte] |= mask;
  }

  portENTER_CRITICAL(&plane_mux);
  this->ready_ = true;
  portEXIT_CRITICAL(&plane_mux);
}

void GrayPanel::dump_config() {
  const uint32_t cycle = this->unit_us_ * ((1u << this->bits_) - 1);
  ESP_LOGCONFIG(TAG,
                "Obegränsad grey panel:\n"
                "  Latch/Clock/Data: GPIO%d / GPIO%d / GPIO%d\n"
                "  Grey levels: %u (%u bit), gamma %.1f\n"
                "  LSB plane: %u µs, refresh: %u Hz\n"
                "  SPI: %u Hz",
                this->latch_pin_, this->clock_pin_, this->data_pin_, 1u << this->bits_, this->bits_, this->gamma_,
                (unsigned) this->unit_us_, (unsigned) (1000000 / cycle), (unsigned) this->spi_frequency_);
  LOG_UPDATE_INTERVAL(this);
}

}  // namespace obegraensad_gray
}  // namespace esphome
