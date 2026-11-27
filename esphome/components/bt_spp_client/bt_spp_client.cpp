#ifdef USE_ESP32

#include "bt_spp_client.h"

#include <algorithm>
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
static const uint32_t INQUIRY_INTERVAL_MS = 30000;
static const uint8_t INQUIRY_LENGTH = 8;  // x 1.28 s
static const uint32_t INQUIRY_TIMEOUT_MS = 20000;
static const uint32_t NAME_TIMEOUT_MS = 10000;
static const uint32_t PREF_BASE = 0xB5EDC1A0;

std::vector<SppClient *> SppClient::clients;
std::mutex SppClient::mutex;
std::deque<SppClient::Event> SppClient::events;
std::deque<SppClient::GapEvent> SppClient::gap_events;
bool SppClient::stack_ok = false;
bool SppClient::spp_ready = false;
SppClient *SppClient::busy = nullptr;
uint32_t SppClient::busy_since = 0;
bool SppClient::inquiring = false;
bool SppClient::inquired_once = false;
uint32_t SppClient::last_inquiry = 0;
bool SppClient::name_pending = false;
uint32_t SppClient::name_since = 0;
SppClient::Bda SppClient::name_bda{};
std::deque<SppClient::Bda> SppClient::name_queue;
std::vector<SppClient::Bda> SppClient::rejected;

void SppClient::set_address(uint64_t address) {
  for (int i = 0; i < 6; i++) {
    this->bda_[i] = (address >> (8 * (5 - i))) & 0xFF;
  }
  this->has_address_ = true;
}

std::string SppClient::address_str() const {
  if (!this->has_address_)
    return "searching";
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", this->bda_[0], this->bda_[1], this->bda_[2],
           this->bda_[3], this->bda_[4], this->bda_[5]);
  return buf;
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
  // Secure simple pairing with no display or keys ("just works"): the bed
  // paired with Windows without a PIN prompt.
  esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
  esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(uint8_t));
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
  uint32_t index = SppClient::clients.size();
  SppClient::clients.push_back(this);

  if (!this->has_address_) {
    // No address in the config: use the one found earlier, or go and look.
    this->discovered_ = true;
    this->pref_ = global_preferences->make_preference<uint64_t>(PREF_BASE + index);
    uint64_t stored = 0;
    if (this->pref_.load(&stored) && stored != 0) {
      this->set_address(stored);
      ESP_LOGI(TAG, "slot %u: remembered device %s", (unsigned) index, this->address_str().c_str());
    }
  }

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
  if (this->discovered_) {
    ESP_LOGCONFIG(TAG, "  Address: %s (discovered by name '%s')", this->address_str().c_str(),
                  this->device_name_.c_str());
  } else {
    ESP_LOGCONFIG(TAG, "  Address: %s", this->address_str().c_str());
  }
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
    case ESP_BT_GAP_AUTH_CMPL_EVT:
      if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
        ESP_LOGI(TAG, "paired with %s", (const char *) param->auth_cmpl.device_name);
      } else {
        // The bed only accepts a new pairing for a few minutes after a power cycle.
        ESP_LOGW(TAG, "pairing failed, status %d", (int) param->auth_cmpl.stat);
      }
      break;

    case ESP_BT_GAP_DISC_RES_EVT: {
      GapEvent g{};
      g.type = GapEvent::FOUND;
      memcpy(g.bda.data(), param->disc_res.bda, 6);
      for (int i = 0; i < param->disc_res.num_prop; i++) {
        esp_bt_gap_dev_prop_t *p = param->disc_res.prop + i;
        if (p->type == ESP_BT_GAP_DEV_PROP_BDNAME && p->len > 0) {
          g.name.assign((const char *) p->val, p->len);
        } else if (p->type == ESP_BT_GAP_DEV_PROP_EIR && g.name.empty()) {
          uint8_t len = 0;
          uint8_t *n = esp_bt_gap_resolve_eir_data((uint8_t *) p->val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &len);
          if (n == nullptr)
            n = esp_bt_gap_resolve_eir_data((uint8_t *) p->val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &len);
          if (n != nullptr && len > 0)
            g.name.assign((const char *) n, len);
        }
      }
      g.name = std::string(g.name.c_str());  // drop anything after a NUL
      std::lock_guard<std::mutex> lock(SppClient::mutex);
      SppClient::gap_events.push_back(std::move(g));
      break;
    }
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
      if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) {
        GapEvent g{};
        g.type = GapEvent::INQUIRY_DONE;
        std::lock_guard<std::mutex> lock(SppClient::mutex);
        SppClient::gap_events.push_back(std::move(g));
      }
      break;
    case ESP_BT_GAP_READ_REMOTE_NAME_EVT: {
      // Only one request is outstanding at a time; the main loop knows whose.
      GapEvent g{};
      g.type = GapEvent::NAME;
      g.ok = param->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS;
      if (g.ok)
        g.name = (const char *) param->read_rmt_name.rmt_name;
      std::lock_guard<std::mutex> lock(SppClient::mutex);
      SppClient::gap_events.push_back(std::move(g));
      break;
    }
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

SppClient *SppClient::find_by_address(const uint8_t *bda) {
  for (auto *c : SppClient::clients) {
    if (c->has_address_ && memcmp(c->bda_, bda, sizeof(esp_bd_addr_t)) == 0)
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
        ESP_LOGI(TAG, "connected to %s, handle %u", c->address_str().c_str(), (unsigned) e.handle);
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

// ------------------------------------------------------- device discovery
void SppClient::consider(const Bda &bda, const std::string &name) {
  if (SppClient::find_by_address(bda.data()) != nullptr)
    return;  // already belongs to a slot
  for (auto *c : SppClient::clients) {
    if (c->has_address_ || c->device_name_.empty())
      continue;
    if (name.compare(0, c->device_name_.size(), c->device_name_) == 0) {
      c->assign_(bda);
      return;
    }
  }
  if (SppClient::rejected.size() < 32 &&
      std::find(SppClient::rejected.begin(), SppClient::rejected.end(), bda) == SppClient::rejected.end()) {
    // Either the name does not match or every slot is taken.
    bool free_slot = false;
    for (auto *c : SppClient::clients)
      free_slot |= !c->has_address_;
    if (free_slot)
      SppClient::rejected.push_back(bda);
  }
}

void SppClient::assign_(const Bda &bda) {
  memcpy(this->bda_, bda.data(), 6);
  this->has_address_ = true;
  this->attempted_ = false;
  uint64_t v = 0;
  for (int i = 0; i < 6; i++)
    v = (v << 8) | bda[i];
  this->pref_.save(&v);
  ESP_LOGI(TAG, "found '%s' at %s; assigned and stored", this->device_name_.c_str(), this->address_str().c_str());
}

void SppClient::process_gap_events() {
  std::deque<GapEvent> pending;
  {
    std::lock_guard<std::mutex> lock(SppClient::mutex);
    pending.swap(SppClient::gap_events);
  }
  for (auto &g : pending) {
    switch (g.type) {
      case GapEvent::FOUND:
        if (SppClient::find_by_address(g.bda.data()) != nullptr)
          break;
        if (!g.name.empty()) {
          ESP_LOGD(TAG, "inquiry: %02X:%02X:%02X:%02X:%02X:%02X '%s'", g.bda[0], g.bda[1], g.bda[2], g.bda[3],
                   g.bda[4], g.bda[5], g.name.c_str());
          SppClient::consider(g.bda, g.name);
        } else if (SppClient::name_queue.size() < 8 &&
                   std::find(SppClient::name_queue.begin(), SppClient::name_queue.end(), g.bda) ==
                       SppClient::name_queue.end() &&
                   std::find(SppClient::rejected.begin(), SppClient::rejected.end(), g.bda) ==
                       SppClient::rejected.end()) {
          SppClient::name_queue.push_back(g.bda);  // no name in the result; ask for it afterwards
        }
        break;
      case GapEvent::NAME:
        if (!SppClient::name_pending)
          break;
        SppClient::name_pending = false;
        if (g.ok) {
          const Bda &b = SppClient::name_bda;
          ESP_LOGD(TAG, "name of %02X:%02X:%02X:%02X:%02X:%02X is '%s'", b[0], b[1], b[2], b[3], b[4], b[5],
                   g.name.c_str());
          SppClient::consider(b, g.name);
        }
        break;
      case GapEvent::INQUIRY_DONE:
        if (SppClient::inquiring) {
          SppClient::inquiring = false;
          ESP_LOGD(TAG, "inquiry finished");
        }
        break;
    }
  }
}

void SppClient::discovery_tick() {
  uint32_t now = millis();
  if (SppClient::inquiring) {
    if (now - SppClient::last_inquiry > INQUIRY_TIMEOUT_MS)
      SppClient::inquiring = false;  // the "stopped" event never came
    return;
  }
  if (SppClient::name_pending) {
    if (now - SppClient::name_since > NAME_TIMEOUT_MS)
      SppClient::name_pending = false;
    return;
  }
  if (SppClient::busy != nullptr)
    return;  // a connection attempt is running; do not disturb it

  bool searching = false;
  for (auto *c : SppClient::clients)
    searching |= !c->has_address_;
  if (!searching) {
    SppClient::name_queue.clear();
    return;
  }

  if (!SppClient::name_queue.empty()) {
    SppClient::name_bda = SppClient::name_queue.front();
    SppClient::name_queue.pop_front();
    esp_bd_addr_t bda;
    memcpy(bda, SppClient::name_bda.data(), 6);
    if (esp_bt_gap_read_remote_name(bda) == ESP_OK) {
      SppClient::name_pending = true;
      SppClient::name_since = now;
    }
    return;
  }

  if (SppClient::inquired_once && now - SppClient::last_inquiry < INQUIRY_INTERVAL_MS)
    return;
  esp_err_t err = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, INQUIRY_LENGTH, 0);
  SppClient::inquired_once = true;
  SppClient::last_inquiry = now;
  if (err == ESP_OK) {
    SppClient::inquiring = true;
    ESP_LOGI(TAG, "searching for beds (Bluetooth inquiry)");
  } else {
    ESP_LOGW(TAG, "start inquiry: %s", esp_err_to_name(err));
  }
}

void SppClient::loop() {
  // The first instance drains the shared event queues for everyone.
  if (SppClient::clients[0] == this) {
    SppClient::process_events();
    SppClient::process_gap_events();
    if (SppClient::spp_ready)
      SppClient::discovery_tick();
  }

  if (!SppClient::spp_ready || !this->has_address_)
    return;

  uint32_t now = millis();
  if (SppClient::busy == this && now - SppClient::busy_since > ATTEMPT_TIMEOUT_MS) {
    this->fail_("attempt timed out");
    return;
  }
  // Only one discovery/connect runs at a time across all clients, and never
  // during an inquiry or a name request.
  if (this->state_ == State::IDLE && SppClient::busy == nullptr && !SppClient::inquiring &&
      !SppClient::name_pending && (!this->attempted_ || now - this->last_attempt_ >= RETRY_INTERVAL_MS)) {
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
  ESP_LOGW(TAG, "%s: %s; retrying in %us", this->address_str().c_str(), why, (unsigned) (RETRY_INTERVAL_MS / 1000));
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

void SppClient::forget() {
  if (!this->has_address_)
    return;
  ESP_LOGI(TAG, "forgetting %s", this->address_str().c_str());
  if (this->state_ == State::CONNECTED) {
    esp_spp_disconnect(this->handle_);
    this->set_disconnected_();
  } else if (SppClient::busy == this) {
    this->fail_("forgotten");
  }
  esp_bt_gap_remove_bond_device(this->bda_);
  if (this->discovered_) {
    Bda old;
    memcpy(old.data(), this->bda_, 6);
    SppClient::rejected.erase(std::remove(SppClient::rejected.begin(), SppClient::rejected.end(), old),
                              SppClient::rejected.end());
    memset(this->bda_, 0, sizeof(this->bda_));
    this->has_address_ = false;
    uint64_t zero = 0;
    this->pref_.save(&zero);
    SppClient::inquired_once = false;  // search again right away
  }
  this->attempted_ = false;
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
