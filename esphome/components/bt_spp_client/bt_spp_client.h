#pragma once

#ifdef USE_ESP32

#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <esp_gap_bt_api.h>
#include <esp_spp_api.h>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome {
namespace bt_spp_client {

enum class State : uint8_t { IDLE, DISCOVERING, CONNECTING, CONNECTED };

/// One outgoing Bluetooth Classic serial (SPP) connection.
///
/// Several instances share one Bluetooth stack. Stack callbacks run on the
/// Bluetooth task; they are queued and handled in loop() so that automations
/// always run on the main ESPHome loop.
class SppClient : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BLUETOOTH; }

  void set_address(uint64_t address);
  void set_channel(uint8_t channel) { this->channel_ = channel; }
  void set_pin_code(const std::string &pin) { this->pin_ = pin; }
  void set_authenticate(bool authenticate) { this->authenticate_ = authenticate; }

  bool connected() const { return this->state_ == State::CONNECTED; }
  bool write(const std::vector<uint8_t> &data);
  bool write_str(const std::string &data) { return this->write(std::vector<uint8_t>(data.begin(), data.end())); }

  void add_on_connect_callback(std::function<void()> &&cb) { this->connect_cb_.add(std::move(cb)); }
  void add_on_disconnect_callback(std::function<void()> &&cb) { this->disconnect_cb_.add(std::move(cb)); }
  void add_on_data_callback(std::function<void(std::vector<uint8_t>)> &&cb) { this->data_cb_.add(std::move(cb)); }

 protected:
  struct Event {
    esp_spp_cb_event_t type;
    esp_spp_status_t status;
    uint32_t handle;
    esp_bd_addr_t bda;
    uint8_t scn;
    std::vector<uint8_t> data;
  };

  static void spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param);
  static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
  static bool init_stack();
  static void process_events();
  static SppClient *find_by_handle(uint32_t handle);
  static SppClient *find_by_address(const esp_bd_addr_t bda);

  void start_attempt_();
  void connect_(uint8_t scn);
  void fail_(const char *why);
  void set_disconnected_();

  esp_bd_addr_t bda_{};
  uint8_t channel_{0};
  std::string pin_{"0000"};
  bool authenticate_{false};

  State state_{State::IDLE};
  uint32_t handle_{0};
  uint32_t last_attempt_{0};
  bool attempted_{false};

  CallbackManager<void()> connect_cb_;
  CallbackManager<void()> disconnect_cb_;
  CallbackManager<void(std::vector<uint8_t>)> data_cb_;

  // Shared between all instances.
  static std::vector<SppClient *> clients;
  static std::mutex mutex;
  static std::deque<Event> events;
  static bool stack_ok;
  static bool spp_ready;
  static SppClient *busy;  // the one client allowed to discover/connect right now
  static uint32_t busy_since;
};

class SppConnectTrigger : public Trigger<> {
 public:
  explicit SppConnectTrigger(SppClient *parent) {
    parent->add_on_connect_callback([this]() { this->trigger(); });
  }
};

class SppDisconnectTrigger : public Trigger<> {
 public:
  explicit SppDisconnectTrigger(SppClient *parent) {
    parent->add_on_disconnect_callback([this]() { this->trigger(); });
  }
};

class SppDataTrigger : public Trigger<std::vector<uint8_t>> {
 public:
  explicit SppDataTrigger(SppClient *parent) {
    parent->add_on_data_callback([this](std::vector<uint8_t> data) { this->trigger(data); });
  }
};

}  // namespace bt_spp_client
}  // namespace esphome

#endif  // USE_ESP32
