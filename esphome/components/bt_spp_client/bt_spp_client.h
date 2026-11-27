#pragma once

#ifdef USE_ESP32

#include <array>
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
#include "esphome/core/preferences.h"

namespace esphome {
namespace bt_spp_client {

enum class State : uint8_t { IDLE, DISCOVERING, CONNECTING, CONNECTED };

/// One outgoing Bluetooth Classic serial (SPP) connection.
///
/// Several instances share one Bluetooth stack. Stack callbacks run on the
/// Bluetooth task; they are queued and handled in loop() so that automations
/// always run on the main ESPHome loop.
///
/// An instance without a configured address finds its device itself: the
/// shared stack runs a Classic inquiry, and the first unclaimed device whose
/// name starts with the instance's device_name is assigned to it and stored in
/// flash. forget() clears that assignment and the pairing.
class SppClient : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BLUETOOTH; }

  void set_address(uint64_t address);
  void set_device_name(const std::string &name) { this->device_name_ = name; }
  void set_channel(uint8_t channel) { this->channel_ = channel; }
  void set_pin_code(const std::string &pin) { this->pin_ = pin; }
  void set_authenticate(bool authenticate) { this->authenticate_ = authenticate; }

  bool connected() const { return this->state_ == State::CONNECTED; }
  bool has_address() const { return this->has_address_; }
  /// "AA:BB:CC:DD:EE:FF", or "searching" while no device is assigned.
  std::string address_str() const;
  /// Drop the connection, the pairing and (if it was discovered) the address.
  void forget();

  bool write(const std::vector<uint8_t> &data);
  bool write_str(const std::string &data) { return this->write(std::vector<uint8_t>(data.begin(), data.end())); }

  void add_on_connect_callback(std::function<void()> &&cb) { this->connect_cb_.add(std::move(cb)); }
  void add_on_disconnect_callback(std::function<void()> &&cb) { this->disconnect_cb_.add(std::move(cb)); }
  void add_on_data_callback(std::function<void(std::vector<uint8_t>)> &&cb) { this->data_cb_.add(std::move(cb)); }

 protected:
  using Bda = std::array<uint8_t, 6>;

  struct Event {
    esp_spp_cb_event_t type;
    esp_spp_status_t status;
    uint32_t handle;
    esp_bd_addr_t bda;
    uint8_t scn;
    std::vector<uint8_t> data;
  };

  struct GapEvent {
    enum Type : uint8_t { FOUND, NAME, INQUIRY_DONE } type;
    Bda bda;
    bool ok;
    std::string name;
  };

  static void spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param);
  static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
  static bool init_stack();
  static void process_events();
  static void process_gap_events();
  static void discovery_tick();
  static void consider(const Bda &bda, const std::string &name);
  static SppClient *find_by_handle(uint32_t handle);
  static SppClient *find_by_address(const uint8_t *bda);

  void assign_(const Bda &bda);
  void start_attempt_();
  void connect_(uint8_t scn);
  void fail_(const char *why);
  void set_disconnected_();

  esp_bd_addr_t bda_{};
  bool has_address_{false};
  bool discovered_{false};  // address comes from discovery, not from the config
  std::string device_name_{"LP BED CONTROL"};
  ESPPreferenceObject pref_;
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
  static std::deque<GapEvent> gap_events;
  static bool stack_ok;
  static bool spp_ready;
  static SppClient *busy;  // the one client allowed to discover/connect right now
  static uint32_t busy_since;

  // Device discovery (Classic inquiry), shared.
  static bool inquiring;
  static bool inquired_once;
  static uint32_t last_inquiry;
  static bool name_pending;  // a remote-name request is outstanding
  static uint32_t name_since;
  static Bda name_bda;
  static std::deque<Bda> name_queue;  // found without a name; ask for it
  static std::vector<Bda> rejected;   // names that did not match; do not ask again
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
