#ifdef USE_ESP32

#include "bt_spp_client.h"

#include <cstring>

#include <esp_bt.h>
#include <esp_bt_device.h>
#include <esp_bt_main.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace bt_spp_client {

static const char *const TAG = "bt_spp_client";

static const uint32_t RETRY_INTERVAL_MS = 10000;
static const uint32_t ATTEMPT_TIMEOUT_MS = 30000;

std::vector<SppClient *> SppClient::clients;
std::mutex SppClient::mutex;
std::deque<SppClient::Event> SppClient::events;
bool SppClient::stack_ok = false;
bool SppClient::spp_ready = false;
SppClient *SppClient::busy = nullptr;
uint32_t SppClient::busy_since = 0;

void SppClient::set_address(uint64_t address) {
  for (int i = 0; i < 6; i++) {
    this->bda_[i] = (address >> (8 * (5 - i))) & 0xFF;
  }
}

// ---------------------------------------------------------------- stack setup
bool SppClient::init_stack() {
  esp_err_t err;
  esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  if ((err = esp_bt_controller_init(&bt_cfg)) != ESP_OK) {
    ESP_LOGE(TAG, "controller init failed: %s", esp_err_to_name(err));
    return false;
  }
  if ((err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT)) != ESP_OK) {
    ESP_LOGE(TAG, "controller enable failed: %s", esp_err_to_name(err));
    return false;
  }
  if ((err = esp_bluedroid_init()) != ESP_OK) {
    ESP_LOGE(TAG, "bluedroid init failed: %s", esp_err_to_name(err));
    return false;
  }
  if ((err = esp_bluedroid_enable()) != ESP_OK) {
    ESP_LOGE(TAG, "bluedroid enable failed: %s", esp_err_to_name(err));
    return false;
  }
  if ((err = esp_bt_gap_register_callback(SppClient::gap_callback)) != ESP_OK) {
    ESP_LOGE(TAG, "gap register failed: %s", esp_err_to_name(err));
    return false;
  }
  if ((err = esp_spp_register_callback(SppClient::spp_callback)) != ESP_OK) {
    ESP_LOGE(TAG, "spp register failed: %s", esp_err_to_name(err));
    return false;
  }
  esp_spp_cfg_t spp_cfg = {};
  spp_cfg.mode = ESP_SPP_MODE_CB;
  spp_cfg.enable_l2cap_ertm = true;
  spp_cfg.tx_buffer_size = 0;
  if ((err = esp_spp_enhanced_init(&spp_cfg)) != ESP_OK) {
    ESP_LOGE(TAG, "spp init failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

void SppClient::setup() {
  bool first = SppClient::clients.empty();
  SppClient::clients.push_back(this);
  if (first) {
    SppClient::stack_ok = SppClient::init_stack();
    if (SppClient::stack_ok) {
      // Legacy (PIN) pairing: answer with a fixed PIN when asked.
      esp_bt_pin_code_t pin = {};
      size_t len = std::min(this->pin_.size(), sizeof(pin));
      memcpy(pin, this->pin_.data(), len);
      esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_FIXED, len, pin);
    }
  }
  if (!SppClient::stack_ok) {
    this->mark_failed();
  }
}

void SppClient::dump_config() {
  ESP_LOGCONFIG(TAG, "Bluetooth SPP client:");
  ESP_LOGCONFIG(TAG, "  Address: %02X:%02X:%02X:%02X:%02X:%02X", this->bda_[0], this->bda_[1], this->bda_[2],
                this->bda_[3], this->bda_[4], this->bda_[5]);
  if (this->channel_ == 0) {
    ESP_LOGCONFIG(TAG, "  Channel: via SDP discovery");
  } else {
    ESP_LOGCONFIG(TAG, "  Channel: %u", this->channel_);
  }
}

// ------------------------------------------------- callbacks (Bluetooth task)
void SppClient::spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param) {
  Event e{};
  e.type = event;
  switch (event) {
    case ESP_SPP_INIT_EVT:
      e.status = param->init.status;
      break;
    case ESP_SPP_DISCOVERY_COMP_EVT:
      e.status = param->disc_comp.status;
      e.scn = param->disc_comp.scn_num > 0 ? param->disc_comp.scn[0] : 0;
      break;
    case ESP_SPP_OPEN_EVT:
      e.status = param->open.status;
      e.handle = param->open.handle;
      memcpy(e.bda, param->open.rem_bda, sizeof(esp_bd_addr_t));
      break;
    case ESP_SPP_CLOSE_EVT:
      e.status = param->close.status;
      e.handle = param->close.handle;
      break;
    case ESP_SPP_DATA_IND_EVT:
      e.handle = param->data_ind.handle;
      e.data.assign(param->data_ind.data, param->data_ind.data + param->data_ind.len);
      break;
    default:
      return;
  }
  std::lock_guard<std::mutex> lock(SppClient::mutex);
  SppClient::events.push_back(std::move(e));
}

void SppClient::gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  switch (event) {
    case ESP_BT_GAP_PIN_REQ_EVT: {
      // clients is only modified during setup(), before any connection exists.
      SppClient *c = SppClient::find_by_address(param->pin_req.bda);
      if (c == nullptr && !SppClient::clients.empty())
        c = SppClient::clients[0];
      if (c == nullptr)
        break;
      esp_bt_pin_code_t pin = {};
      size_t len = std::min(c->pin_.size(), sizeof(pin));
      memcpy(pin, c->pin_.data(), len);
      esp_bt_gap_pin_reply(param->pin_req.bda, true, len, pin);
      break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:
      // Secure simple pairing, numeric comparison: accept.
      esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
      break;
    default:
      break;
  }
}

// --------------------------------------------------------------- main loop
SppClient *SppClient::find_by_handle(uint32_t handle) {
  for (auto *c : SppClient::clients) {
    if (c->state_ == State::CONNECTED && c->handle_ == handle)
      return c;
  }
  return nullptr;
}

SppClient *SppClient::find_by_address(const esp_bd_addr_t bda) {
  for (auto *c : SppClient::clients) {
    if (memcmp(c->bda_, bda, sizeof(esp_bd_addr_t)) == 0)
      return c;
  }
  return nullptr;
}

void SppClient::process_events() {
  std::deque<Event> pending;
  {
    std::lock_guard<std::mutex> lock(SppClient::mutex);
    pending.swap(SppClient::events);
  }
  for (auto &e : pending) {
    switch (e.type) {
      case ESP_SPP_INIT_EVT:
        SppClient::spp_ready = e.status == ESP_SPP_SUCCESS;
        ESP_LOGI(TAG, "SPP stack %s", SppClient::spp_ready ? "ready" : "failed to start");
        break;

      case ESP_SPP_DISCOVERY_COMP_EVT: {
        SppClient *c = SppClient::busy;
        if (c == nullptr || c->state_ != State::DISCOVERING)
          break;
        if (e.status == ESP_SPP_SUCCESS && e.scn != 0) {
          ESP_LOGI(TAG, "SDP: serial port on channel %u", e.scn);
          c->connect_(e.scn);
        } else {
          c->fail_("SDP found no serial port service");
        }
        break;
      }

      case ESP_SPP_OPEN_EVT: {
        SppClient *c = SppClient::find_by_address(e.bda);
        if (c == nullptr || c->state_ != State::CONNECTING)
          c = SppClient::busy;
        if (c == nullptr)
          break;
        if (e.status != ESP_SPP_SUCCESS) {
          c->fail_("connection refused or timed out");
          break;
        }
        c->handle_ = e.handle;
        c->state_ = State::CONNECTED;
        if (SppClient::busy == c)
          SppClient::busy = nullptr;
        ESP_LOGI(TAG, "connected, handle %u", (unsigned) e.handle);
        c->connect_cb_.call();
        break;
      }

      case ESP_SPP_CLOSE_EVT: {
        SppClient *c = SppClient::find_by_handle(e.handle);
        if (c != nullptr) {
          ESP_LOGW(TAG, "disconnected, handle %u", (unsigned) e.handle);
          c->set_disconnected_();
        } else if (SppClient::busy != nullptr && SppClient::busy->state_ == State::CONNECTING) {
          // A failed connect can be reported as a close without an open.
          SppClient::busy->fail_("closed while connecting");
        }
        break;
      }

      case ESP_SPP_DATA_IND_EVT: {
        SppClient *c = SppClient::find_by_handle(e.handle);
        if (c != nullptr)
          c->data_cb_.call(e.data);
        break;
      }

      default:
        break;
    }
  }
}

void SppClient::loop() {
  // The first instance drains the shared event queue for everyone.
  if (SppClient::clients[0] == this)
    SppClient::process_events();

  if (!SppClient::spp_ready)
    return;

  uint32_t now = millis();
  if (SppClient::busy == this && now - SppClient::busy_since > ATTEMPT_TIMEOUT_MS) {
    this->fail_("attempt timed out");
    return;
  }
  // Only one discovery/connect runs at a time across all clients.
  if (this->state_ == State::IDLE && SppClient::busy == nullptr &&
      (!this->attempted_ || now - this->last_attempt_ >= RETRY_INTERVAL_MS)) {
    this->start_attempt_();
  }
}

void SppClient::start_attempt_() {
  this->attempted_ = true;
  this->last_attempt_ = millis();
  SppClient::busy = this;
  SppClient::busy_since = this->last_attempt_;
  if (this->channel_ != 0) {
    this->connect_(this->channel_);
    return;
  }
  this->state_ = State::DISCOVERING;
  esp_err_t err = esp_spp_start_discovery(this->bda_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "start discovery: %s", esp_err_to_name(err));
    this->fail_("could not start SDP discovery");
  }
}

void SppClient::connect_(uint8_t scn) {
  this->state_ = State::CONNECTING;
  esp_spp_sec_t sec = this->authenticate_ ? (ESP_SPP_SEC_AUTHENTICATE | ESP_SPP_SEC_ENCRYPT) : ESP_SPP_SEC_NONE;
  esp_err_t err = esp_spp_connect(sec, ESP_SPP_ROLE_MASTER, scn, this->bda_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
    this->fail_("could not start connection");
  }
}

void SppClient::fail_(const char *why) {
  ESP_LOGW(TAG, "%02X:%02X:%02X:%02X:%02X:%02X: %s; retrying in %us", this->bda_[0], this->bda_[1], this->bda_[2],
           this->bda_[3], this->bda_[4], this->bda_[5], why, (unsigned) (RETRY_INTERVAL_MS / 1000));
  this->state_ = State::IDLE;
  this->handle_ = 0;
  this->last_attempt_ = millis();
  if (SppClient::busy == this)
    SppClient::busy = nullptr;
}

void SppClient::set_disconnected_() {
  this->state_ = State::IDLE;
  this->handle_ = 0;
  this->last_attempt_ = millis();
  this->disconnect_cb_.call();
}

bool SppClient::write(const std::vector<uint8_t> &data) {
  if (this->state_ != State::CONNECTED) {
    ESP_LOGW(TAG, "write dropped: not connected");
    return false;
  }
  if (data.empty())
    return true;
  // The stack copies the buffer. Congestion is ignored: commands are tiny.
  esp_err_t err = esp_spp_write(this->handle_, data.size(), const_cast<uint8_t *>(data.data()));
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "write: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

}  // namespace bt_spp_client
}  // namespace esphome

#endif  // USE_ESP32
