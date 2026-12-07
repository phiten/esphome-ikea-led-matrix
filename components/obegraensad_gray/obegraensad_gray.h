#pragma once

#include "esphome/core/component.h"
#include "esphome/components/display/display_buffer.h"

#include <driver/gptimer.h>

namespace esphome {
namespace obegraensad_gray {

static const int WIDTH = 16;
static const int HEIGHT = 16;
static const int PIXELS = WIDTH * HEIGHT;
static const int PLANE_BYTES = PIXELS / 8;
static const int MAX_BITS = 8;

/// IKEA Obegränsad panel with per-pixel brightness.
///
/// The LED drivers can only switch each LED on or off. Grey levels come from
/// binary code modulation: every frame is split into bit planes, and plane k
/// stays lit for unit_us << k. A hardware timer interrupt shifts out the next
/// plane while the current one is lit and latches it at the plane boundary.
/// Global brightness stays on the EN pin (e.g. a ledc light).
class GrayPanel : public display::DisplayBuffer {
 public:
  void set_pins(int latch, int clock, int data) {
    this->latch_pin_ = latch;
    this->clock_pin_ = clock;
    this->data_pin_ = data;
  }
  void set_bit_depth(uint8_t bits) { this->bits_ = bits; }
  void set_unit_us(uint32_t us) { this->unit_us_ = us; }
  void set_gamma(float gamma) { this->gamma_ = gamma; }
  void set_spi_frequency(uint32_t hz) { this->spi_frequency_ = hz; }

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  display::DisplayType get_display_type() override { return display::DisplayType::DISPLAY_TYPE_GRAYSCALE; }
  void fill(Color color) override;

  /// Called from the timer interrupt.
  void on_timer_();

 protected:
  void draw_absolute_pixel_internal(int x, int y, Color color) override;
  int get_width_internal() override { return WIDTH; }
  int get_height_internal() override { return HEIGHT; }

  static uint8_t value_of_(Color c);
  void build_planes_();

  int latch_pin_{12};
  int clock_pin_{14};
  int data_pin_{27};
  uint8_t bits_{6};
  uint32_t unit_us_{50};
  float gamma_{2.2f};
  uint32_t spi_frequency_{10000000};

  // pixel (y * 16 + x) -> position in the shift register chain
  uint8_t chain_pos_[PIXELS];
  // 8-bit brightness -> grey level (0 .. 2^bits - 1)
  uint8_t gamma_lut_[256];

  // double-buffered bit planes; the interrupt swaps at the start of a cycle
  uint8_t planes_[2][MAX_BITS][PLANE_BYTES] = {};
  volatile uint8_t front_{0};
  volatile bool ready_{false};
  uint8_t plane_{0};

  gptimer_handle_t timer_{nullptr};
  bool timer_ok_{false};
};

}  // namespace obegraensad_gray
}  // namespace esphome
