#include "comfortnet.h"
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <utility>
#ifndef ARDUINO
#include "esp_timer.h"
#endif
#include "esphome/core/helpers.h"

namespace comfortnet {

static const char *const TAG = "comfortnet";

static const uint32_t RECEIVE_TIMEOUT = 500;   // How long we will wait to receive a full message
static const uint32_t REQUEST_TIMEOUT = 3000;  // How long we will wait for a reply to a request
static const uint32_t R2R_FALLBACK_TIMEOUT = 15000;  // Switch to direct-poll fallback if R2R is absent
static const uint32_t NETWORK_TIMEOUT =
    120000;  // We need to make sure our address is renewed at least every 120 seconds (Networking Specification 9.1.2)
static const uint32_t SILENCE_TIMEOUT = 60000;  // How long we will wait for any message, before assuming the network is
                                                // unavailable (This is not official spec,
                                                // but for monitoring purposes. May need adjustment.)

// Packet information
static const uint8_t PACKET_HEADER_SIZE = 10;
static const uint8_t PACKET_CRC_SIZE = 2;

// Header indices (Relative to packet)
static const uint8_t DESTINATION_ADDRESS_POS = 0;
static const uint8_t SOURCE_ADDRESS_POS = 1;
static const uint8_t SUBNET_POS = 2;
static const uint8_t SEND_METHOD_POS = 3;
static const uint8_t SEND_PARAMETER_1_POS = 4; /* Extra data for send method */
static const uint8_t SEND_PARAMETER_2_POS = 5; /* Generally 0 on sending, as coordinator will fill it with the ID of the
                                    target device when routing packets */
static const uint8_t SOURCE_NODE_TYPE_POS = 6;
static const uint8_t MESSAGE_TYPE_POS = 7;
static const uint8_t PACKET_NUMBER_POS =
    8; /* Defined in ClimateTalk Alliance CT2.0 CT-485 API Reference Revision 01 4.3 - Packet Number*/
static const uint8_t PAYLOAD_LENGTH_POS = 9; /* 0-MAX_PAYLOAD_SIZE */

static const uint8_t CMD_HEADER_SIZE = 2;
static const uint8_t USER_MENU_REQUEST_SIZE = 6;
static const uint16_t GOODMAN_MANUFACTURER_ID = 0x0014;
static const uint32_t GOODMAN_MENU_POLL_INTERVAL = 15000;
// Keep the bus passive while Wi-Fi and the ESPHome API log client connect.
static const uint32_t PRIMARY_PROBE_MS = 15000;
static const uint32_t PRIMARY_DISCOVERY_TIMEOUT_MS = 1500;
static const uint8_t PRIMARY_DISCOVERY_MAX_ATTEMPTS = 2;
static const uint32_t PRIMARY_RESPONSE_TIMEOUT_MS = 3000;
static const uint32_t PRIMARY_NODE_LIST_INTERVAL_MS = 90000;
static const uint32_t PRIMARY_R2R_RX_WINDOW_MS = 1000;
static const uint32_t PRIMARY_REBIND_MIN_ADVERTISE_MS = 5000;
static const uint8_t PRIMARY_REBIND_MIN_NODE_LISTS = 4;
static const uint8_t PRIMARY_REBIND_MAX_PROBES = 4;  // Initial probe plus three retries.
static const uint32_t PRIMARY_DEMAND_INTERVAL_MS = 5000;
static const uint32_t PRIMARY_STATUS_INTERVAL_MS = 10000;
static const uint32_t PRIMARY_MINIMUM_SLOT_DELAY_MS = 100;
static constexpr Subnet GOODMAN_PRIMARY_SUBNET = static_cast<Subnet>(0x01);
static constexpr Subnet GOODMAN_EQUIPMENT_SUBNET = static_cast<Subnet>(0x02);
static constexpr NodeAddress GOODMAN_PRIMARY_ADDRESS = static_cast<NodeAddress>(0xFF);
static constexpr NodeAddress GOODMAN_THERMOSTAT_ADDRESS = static_cast<NodeAddress>(0x01);
static constexpr NodeAddress GOODMAN_FURNACE_ADDRESS = static_cast<NodeAddress>(0x01);
static constexpr uint8_t GOODMAN_APPLICATION_PACKET_NUMBER = 0x20;

struct UserMenuSelector {
  uint8_t menu_file;
  uint8_t main_menu;
  uint8_t sub_menu;
};

static const std::array<UserMenuSelector, 9> GOODMAN_MENU_POLL_SELECTORS{{
    {0x01, 0x00, 0x00},  // Root menu
    {0x01, 0x01, 0x0B},  // Model number (raw fallback)
    {0x01, 0x01, 0x0C},  // Serial number (raw fallback)
    {0x01, 0x01, 0x0D},  // Software version (raw fallback)
    {0x01, 0x02, 0x00},  // Fault history and CLR options
    {0x01, 0x04, 0x00},  // Heating setup overview
    {0x01, 0x02, 0x0F},  // Operating mode
    {0x01, 0x02, 0x10},  // CFM
    {0x01, 0x06, 0x00},  // Non-communicating cooling setup overview
}};

// Data indices (Relative to data, not packet)
static const uint8_t ACK_POS = 0;

static const uint8_t CONTROL_CMD_POS = 0;
static const uint8_t CONTROL_CMD_SIZE = 2;  // Length of control command header

static const uint8_t DISCOVERY_NODE_TYPE_POS = 0;

static const uint8_t TOKEN_OFFER_NODE_TYPE_POS = 0;

static const uint8_t ADDRESS_NODE_ID_POS = 0;
static const uint8_t ADDRESS_SUBNET_POS = 1;
static const uint8_t ADDRESS_MAC_POS = 2;

// ComfortnetData keys for listeners
static const std::string DATA_KEY_NETWORK_STATUS = "NETWORK_STATUS";
static const std::string DATA_KEY_PENDING_MESSAGE_COUNT = "PENDING_MESSAGE_COUNT";
static const std::string DATA_KEY_USER_MENU_RESPONSE = "USER_MENU_RESPONSE";

static std::string format_hex_pretty_(const uint8_t *data, std::size_t data_len, char separator = '.') {
  static const char HEX_DIGITS[] = "0123456789ABCDEF";
  std::string output;
  output.reserve(data_len == 0 ? 0 : data_len * 3 - 1);
  for (size_t i = 0; i < data_len; i++) {
    if (i != 0) {
      output.push_back(separator);
    }
    output.push_back(HEX_DIGITS[data[i] >> 4]);
    output.push_back(HEX_DIGITS[data[i] & 0x0F]);
  }
  return output;
}

static std::string format_user_menu_display_(const uint8_t *data, uint8_t data_len) {
  std::string display;
  for (uint8_t i = 0; i < data_len; i++) {
    const uint8_t value = data[i];
    if (value == 0xC2 && i + 1 < data_len) {
      char marker[8];
      snprintf(marker, sizeof(marker), "<C2:%02X>", data[++i]);
      display.append(marker);
    } else if (value == 0xE0) {
      display.append(" | ");
    } else if (value == 0xE8) {
      display.append(" [selected] ");
    } else if (value == 0xB6 || value == 0xB7 || value == 0xC3) {
      while (!display.empty() && display.back() == ' ') {
        display.pop_back();
      }
      if (!display.empty() && display.back() != '\n') {
        display.push_back('\n');
      }
    } else if (value >= 0x20 && value <= 0x7E) {
      display.push_back(static_cast<char>(value));
    } else {
      char marker[5];
      snprintf(marker, sizeof(marker), "<%02X>", value);
      display.append(marker);
    }
  }
  while (!display.empty() && (display.back() == '\n' || display.back() == ' ')) {
    display.pop_back();
  }
  return display;
}

static std::string trim_copy_(std::string value) {
  const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch); });
  const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
  if (first >= last) {
    return {};
  }
  return std::string(first, last);
}

static std::map<std::string, std::string> decode_selected_menu_values_(const uint8_t *data, uint8_t data_len) {
  std::map<std::string, std::string> selected_values;
  std::string label;
  std::string segment;
  bool selected_segment = false;

  auto finish_segment = [&]() {
    const std::string value = trim_copy_(segment);
    if (!value.empty()) {
      if (label.empty()) {
        label = value;
      } else if (selected_segment) {
        selected_values[label] = value;
      }
    }
    segment.clear();
    selected_segment = false;
  };
  auto finish_entry = [&]() {
    finish_segment();
    label.clear();
  };

  for (uint8_t i = 0; i < data_len; i++) {
    const uint8_t value = data[i];
    if (value == 0xC2 && i + 1 < data_len) {
      finish_entry();
      i++;
    } else if (value == 0xC3 || value == 0xA7) {
      finish_entry();
    } else if (value == 0xE0) {
      finish_segment();
    } else if (value == 0xE8) {
      finish_segment();
      selected_segment = true;
    } else if (value >= 0x20 && value <= 0x7E) {
      segment.push_back(static_cast<char>(value));
    }
  }
  finish_entry();
  return selected_values;
}

static bool parse_menu_number_(const std::string &text, float *value) {
  const std::string normalized = trim_copy_(text);
  if (normalized.empty()) {
    return false;
  }
  char *end = nullptr;
  const float parsed = std::strtof(normalized.c_str(), &end);
  if (end == normalized.c_str()) {
    return false;
  }
  while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) {
    end++;
  }
  if (*end == '%') {
    end++;
  }
  while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) {
    end++;
  }
  if (*end != '\0') {
    return false;
  }
  *value = parsed;
  return true;
}

static std::string menu_value_after_label_(const std::string &display, const std::string &label) {
  const size_t label_pos = display.find(label);
  if (label_pos == std::string::npos) {
    return {};
  }
  size_t value_pos = label_pos + label.size();
  while (value_pos < display.size() && std::isspace(static_cast<unsigned char>(display[value_pos]))) {
    value_pos++;
  }
  if (value_pos < display.size() && display[value_pos] == '|') {
    value_pos++;
    while (value_pos < display.size() && std::isspace(static_cast<unsigned char>(display[value_pos]))) {
      value_pos++;
    }
  }
  const size_t line_end = display.find('\n', value_pos);
  return trim_copy_(display.substr(value_pos, line_end == std::string::npos ? std::string::npos : line_end - value_pos));
}

void Comfortnet::queue_message(PendingMessage message) {
  pending_messages_.push(std::move(message));
  publish_pending_message_count_();
}

void Comfortnet::primary_setup_(uint32_t now) {
  this->session_id_.setRandom();
  this->node_id_ = GOODMAN_PRIMARY_ADDRESS;
  this->subnet_ = GOODMAN_PRIMARY_SUBNET;
  this->primary_started_ = true;
  this->primary_conflict_ = false;
  this->primary_furnace_status_.valid = false;
  this->primary_furnace_discovered_ = false;
  this->primary_discovery_queued_ = false;
  this->primary_discovery_sent_ = false;
  this->primary_discovery_attempts_ = 0;
  this->primary_address_sent_ = false;
  this->primary_sent_assignment_payload_.clear();
  this->primary_waiting_response_ = false;
  this->primary_inflight_from_pending_ = false;
  this->primary_state_ = PrimaryControllerState::PROBING;
  this->primary_started_at_ = now;
  this->primary_last_node_list_at_ = now;
  this->primary_node_list_tx_count_ = 0;
  this->primary_r2r_due_ = false;
  this->primary_r2r_rx_window_ = false;
  this->primary_last_demand_at_ = now;
  this->primary_last_status_at_ = now;
  this->primary_last_tx_at_ = now;
  this->primary_last_node_list_ack_at_ = 0;
  this->primary_response_attempts_ = 0;
  std::queue<PrimaryTxFrame>().swap(this->primary_tx_queue_);
  std::queue<PendingMessage>().swap(this->pending_messages_);
  this->polling_due_ = false;
  this->poll_request_pending_ = false;
  this->direct_poll_mode_ = false;
  this->node_list_size_ = 0;
  this->last_address_confirm_time_ = now;
  this->last_read_time_ = now;
  this->primary_publish_network_status_(false);
  ESP_LOGW(TAG,
           "EXPERIMENTAL primary mode started: source=0xFF subnet=0x01 type=0x%02X; "
           "listening only for %u ms before discovery to allow API log attachment",
           static_cast<unsigned int>(this->device_type_), static_cast<unsigned int>(PRIMARY_PROBE_MS));
}

void Comfortnet::primary_publish_network_status_(bool connected) {
  call_listener_(DATA_KEY_NETWORK_STATUS,
                 (struct ComfortnetData) {this->device_type_, ComfortnetData::DataType::BOOLEAN, connected});
}

void Comfortnet::queue_primary_frame_(NodeAddress destination, Subnet subnet, SendMethod method, uint8_t parameter_1,
                                      uint8_t parameter_2, MessageType message_type,
                                      const std::vector<uint8_t> &payload, bool expects_response,
                                      bool require_arbitration, NodeAddress source) {
  if (!this->primary_started_ || this->primary_conflict_ ||
      this->primary_state_ == PrimaryControllerState::ERROR) {
    ESP_LOGW(TAG, "Primary-mode TX suppressed while controller is not in a usable state");
    return;
  }
  if (message_type == MessageType::SET_NETWORK_NODE_LIST ||
      message_type == MessageType::REQUEST_TO_RECEIVE_RESPONSE) {
    // Replace the periodic frame in place so repeated timeouts cannot keep
    // pushing the node list or R2R grant to the back of the queue.
    const auto queued_count = this->primary_tx_queue_.size();
    bool replaced = false;
    for (size_t i = 0; i < queued_count; ++i) {
      auto queued = std::move(this->primary_tx_queue_.front());
      this->primary_tx_queue_.pop();
      if (queued.message_type == message_type) {
        if (replaced) continue;
        queued = PrimaryTxFrame{destination, source, subnet, method, parameter_1, parameter_2, this->device_type_,
                                message_type, payload, expects_response, require_arbitration, 0};
        replaced = true;
      }
      this->primary_tx_queue_.push(std::move(queued));
    }
    if (replaced) return;
  }
  if (this->primary_tx_queue_.size() >= 32) {
    ESP_LOGE(TAG, "Primary-mode transmit queue full; dropping message 0x%02X",
             static_cast<unsigned int>(message_type));
    return;
  }
  this->primary_tx_queue_.push(PrimaryTxFrame{
      destination, source, subnet, method, parameter_1, parameter_2, this->device_type_,
      message_type, payload, expects_response, require_arbitration, 0});
}

void Comfortnet::queue_primary_routed_(NodeType target_type, MessageType message_type,
                                       const std::vector<uint8_t> &payload) {
  if (target_type == NodeType::GAS_FURNACE) {
    if (message_type == MessageType::SET_CONTROL_COMMAND) {
      // ClimateTalk 2.0 Device-Type routed demand command (Subnet 0x02, Meth 0x02, Params 0x0200)
      this->queue_primary_frame_(NodeAddress::BROADCAST, GOODMAN_EQUIPMENT_SUBNET, SendMethod::NODE_TYPE,
                                 static_cast<uint8_t>(NodeType::GAS_FURNACE), 0, message_type, payload, true, false,
                                 GOODMAN_THERMOSTAT_ADDRESS);
      return;
    }
    this->queue_primary_frame_(this->primary_furnace_address_, GOODMAN_EQUIPMENT_SUBNET, SendMethod::NO_ROUTE,
                               0, 0, message_type, payload, true, false, GOODMAN_THERMOSTAT_ADDRESS);
    return;
  }
  this->queue_primary_frame_(NodeAddress::COORDINATOR, GOODMAN_PRIMARY_SUBNET, SendMethod::NODE_TYPE,
                             static_cast<uint8_t>(target_type), 0, message_type, payload, true, false,
                             GOODMAN_THERMOSTAT_ADDRESS);
}

void Comfortnet::queue_primary_command_(NodeType target_type, CommandType command,
                                        const std::vector<uint8_t> &command_data) {
  std::vector<uint8_t> payload;
  payload.reserve(command_data.size() + CMD_HEADER_SIZE);
  const uint16_t command_id = static_cast<uint16_t>(command);
  payload.push_back(static_cast<uint8_t>(command_id & 0xFF));
  payload.push_back(static_cast<uint8_t>((command_id >> 8) & 0xFF));
  payload.insert(payload.end(), command_data.begin(), command_data.end());
  std::queue<PrimaryTxFrame> retained;
  while (!this->primary_tx_queue_.empty()) {
    auto queued = std::move(this->primary_tx_queue_.front());
    this->primary_tx_queue_.pop();
    const bool same_target = queued.method == SendMethod::NODE_TYPE &&
        queued.parameter_1 == static_cast<uint8_t>(target_type);
    const bool same_command = queued.message_type == MessageType::SET_CONTROL_COMMAND && same_target &&
        queued.payload.size() >= CMD_HEADER_SIZE && queued.payload[0] == payload[0] &&
        queued.payload[1] == payload[1];
    if (!same_command) retained.push(std::move(queued));
  }
  this->primary_tx_queue_ = std::move(retained);
  this->queue_primary_routed_(target_type, MessageType::SET_CONTROL_COMMAND, payload);
}

std::vector<uint8_t> Comfortnet::build_primary_node_list_() const {
  std::vector<uint8_t> payload(16, 0x00);
  // Index = Node Address on Subnet 0x02; Value = NodeType
  payload[0] = 0x00;
  payload[static_cast<uint8_t>(this->primary_furnace_address_)] =
      static_cast<uint8_t>(NodeType::GAS_FURNACE);  // 0x02 at Addr 0x01
  return payload;
}

void Comfortnet::primary_schedule_demands_() {
  if (this->primary_tx_queue_.size() + this->pending_messages_.size() > 12) {
    ESP_LOGW(TAG, "Primary-mode demand refresh deferred; transmit queue depth=%u",
             static_cast<unsigned int>(this->primary_tx_queue_.size() + this->pending_messages_.size()));
    return;
  }

  static int32_t last_sent_cool = -1;
  static int32_t last_sent_aux = -1;
  static int32_t last_sent_fan_pct = -1;
  static int32_t last_sent_fan_mode = -1;

  // Only transmit inactive channels once when transitioning to 0%
  // so a 0% Cool Demand frame does not clear an active Heat Demand on Goodman boards.
  const uint8_t duration = this->trial_demand_guard_ ? 0x10 : 0x20;

  if (this->primary_heat_demand_percent_ > 0 || this->primary_cool_demand_percent_ == 0) {
    this->queue_primary_command_(NodeType::GAS_FURNACE, CommandType::HEAT_DEMAND,
                                 {duration, static_cast<uint8_t>(this->primary_heat_demand_percent_ * 2)});
  }

  if (this->primary_cool_demand_percent_ > 0 || last_sent_cool > 0) {
    this->queue_primary_command_(NodeType::GAS_FURNACE, CommandType::COOL_DEMAND,
                                 {duration, static_cast<uint8_t>(this->primary_cool_demand_percent_ * 2)});
    last_sent_cool = this->primary_cool_demand_percent_;
  }

  if (this->primary_aux_heat_demand_percent_ > 0 || last_sent_aux > 0) {
    this->queue_primary_command_(NodeType::GAS_FURNACE, CommandType::AUX_HEAT_DEMAND,
                                 {duration, static_cast<uint8_t>(this->primary_aux_heat_demand_percent_ * 2)});
    last_sent_aux = this->primary_aux_heat_demand_percent_;
  }

  if (this->primary_fan_demand_percent_ > 0 || this->primary_fan_mode_ != 0 ||
      last_sent_fan_pct > 0 || last_sent_fan_mode > 0) {
    this->queue_primary_command_(NodeType::GAS_FURNACE, CommandType::FAN_DEMAND,
                                 {duration, static_cast<uint8_t>(this->primary_fan_mode_),
                                  static_cast<uint8_t>(this->primary_fan_demand_percent_ * 2)});
    last_sent_fan_pct = this->primary_fan_demand_percent_;
    last_sent_fan_mode = this->primary_fan_mode_;
  }
}


void Comfortnet::primary_loop_(uint32_t now) {
  if (!this->primary_started_ || this->primary_conflict_) {
    return;
  }
  if (this->primary_state_ == PrimaryControllerState::PROBING &&
      now - this->primary_started_at_ >= PRIMARY_PROBE_MS && !this->primary_discovery_sent_ &&
      !this->primary_discovery_queued_) {
    // Try the wildcard first, then the furnace-specific filter seen in the capture.
    const auto filter = this->primary_discovery_attempts_ == 0 ? NodeType::ANY : NodeType::GAS_FURNACE;
    this->queue_primary_frame_(NodeAddress::BROADCAST, Subnet::BROADCAST, SendMethod::NO_ROUTE, 0, 0,
                               MessageType::NODE_DISCOVERY, {static_cast<uint8_t>(filter)}, false, true);
    this->primary_discovery_queued_ = true;
    ESP_LOGW(TAG, "Experimental primary profile queued NODE_DISCOVERY: dst=0x00 src=0xFF subnet=0x00 filter=0x%02X",
             static_cast<unsigned int>(filter));
  }
  if (this->primary_state_ == PrimaryControllerState::DISCOVERY_SENT && this->primary_discovery_sent_ &&
      now - this->primary_discovery_tx_at_ >= PRIMARY_DISCOVERY_TIMEOUT_MS && !this->primary_furnace_discovered_) {
    if (this->primary_discovery_attempts_ < PRIMARY_DISCOVERY_MAX_ATTEMPTS) {
      ESP_LOGW(TAG, "Primary-mode discovery reply timeout; retrying discovery (%u/%u)",
               static_cast<unsigned int>(this->primary_discovery_attempts_ + 1),
               static_cast<unsigned int>(PRIMARY_DISCOVERY_MAX_ATTEMPTS));
      this->primary_discovery_sent_ = false;
      this->primary_state_ = PrimaryControllerState::PROBING;
      this->primary_started_at_ = now - PRIMARY_PROBE_MS;
    } else {
      this->primary_state_ = PrimaryControllerState::ADVERTISING_UNCONFIRMED;
      this->primary_furnace_address_ = GOODMAN_FURNACE_ADDRESS;
      this->primary_last_node_list_at_ = now - PRIMARY_NODE_LIST_INTERVAL_MS;
      this->primary_node_list_tx_count_ = 0;
      this->primary_rebind_probe_attempts_ = 0;
      ESP_LOGW(TAG, "Primary discovery unanswered; advertising 0x14 and probing the existing furnace address with 0x0E");
    }
  }

  if (this->primary_state_ == PrimaryControllerState::DISCOVERY_SENT && this->primary_furnace_discovered_) {
    std::vector<uint8_t> payload;
    payload.reserve(2 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE + 1);
    payload.push_back(static_cast<uint8_t>(this->primary_furnace_address_));
    payload.push_back(static_cast<uint8_t>(GOODMAN_EQUIPMENT_SUBNET));
    this->primary_furnace_mac_.write(payload);
    this->primary_furnace_session_.write(payload);
    payload.push_back(0x01);
    this->queue_primary_frame_(NodeAddress::BROADCAST, Subnet::BROADCAST, SendMethod::NO_ROUTE, 0, 0,
                               MessageType::SET_ADDRESS, payload, true, true);
    this->primary_state_ = PrimaryControllerState::ASSIGNING_FURNACE;
    ESP_LOGI(TAG, "Primary queued one SET_ADDRESS (0x7A) for furnace address=0x%02X subnet=0x%02X",
             static_cast<unsigned int>(this->primary_furnace_address_),
             static_cast<unsigned int>(GOODMAN_EQUIPMENT_SUBNET));
  }

  if ((this->primary_state_ == PrimaryControllerState::ADMITTING_FURNACE ||
       this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED) &&
      now - this->primary_last_node_list_at_ >= PRIMARY_NODE_LIST_INTERVAL_MS) {
    this->primary_last_node_list_at_ = now;
    if (this->primary_state_ == PrimaryControllerState::ACTIVE) {
      // Immediately refresh active demands after 0x14 so the 90s renewal never interrupts a heat/cool cycle
      this->primary_last_demand_at_ = now - PRIMARY_DEMAND_INTERVAL_MS;
    }
    this->queue_primary_frame_(this->primary_furnace_address_, GOODMAN_EQUIPMENT_SUBNET, SendMethod::NO_ROUTE, 0, 0,
                               MessageType::SET_NETWORK_NODE_LIST, this->build_primary_node_list_(), true);
  }
  if (this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED && !this->primary_address_sent_ &&
      this->primary_node_list_tx_count_ > 0 && !this->primary_waiting_response_ &&
      this->message_queued_ == QueuedMessageType::NONE && this->primary_tx_queue_.empty()) {
    if (this->primary_rebind_probe_attempts_ < PRIMARY_REBIND_MAX_PROBES &&
        this->primary_node_list_tx_count_ > this->primary_rebind_probe_attempts_) {
      this->queue_primary_routed_(NodeType::GAS_FURNACE, MessageType::GET_IDENTIFICATION, {});
    } else if (this->primary_rebind_probe_attempts_ >= PRIMARY_REBIND_MAX_PROBES &&
               this->primary_node_list_tx_count_ >= PRIMARY_REBIND_MIN_NODE_LISTS &&
               now - this->primary_first_node_list_tx_at_ >= PRIMARY_REBIND_MIN_ADVERTISE_MS) {
      ESP_LOGW(TAG, "Primary rebind probes unanswered; retrying discovery after %u node-list transmissions",
               static_cast<unsigned int>(this->primary_node_list_tx_count_));
      this->primary_discovery_attempts_ = 0;
      this->primary_discovery_sent_ = false;
      this->primary_state_ = PrimaryControllerState::PROBING;
      this->primary_started_at_ = now - PRIMARY_PROBE_MS;
      return;
    }
  }
  if (this->primary_state_ == PrimaryControllerState::ACTIVE &&
      now - this->primary_last_r2r_at_ >= PRIMARY_NODE_LIST_INTERVAL_MS) {
    this->primary_r2r_due_ = true;
  }
  if (this->primary_state_ == PrimaryControllerState::ACTIVE &&
      now - this->primary_last_demand_at_ >= PRIMARY_DEMAND_INTERVAL_MS) {
    this->primary_last_demand_at_ = now;
    this->primary_schedule_demands_();
  }
  if (this->primary_state_ == PrimaryControllerState::ACTIVE &&
      now - this->primary_last_status_at_ >= PRIMARY_STATUS_INTERVAL_MS) {
    this->primary_last_status_at_ = now;
    this->queue_primary_routed_(NodeType::GAS_FURNACE, MessageType::GET_STATUS, {});
  }
  if (this->primary_state_ == PrimaryControllerState::ACTIVE) {
    this->queue_next_goodman_menu_poll_(now);
  }

  if (this->primary_waiting_response_ && now - this->primary_last_tx_at_ >= PRIMARY_RESPONSE_TIMEOUT_MS) {
    this->primary_waiting_response_ = false;
    if (this->primary_expected_response_ == MessageType::SET_NETWORK_NODE_LIST_RESPONSE) {
      ESP_LOGD(TAG, "Primary node-list response timeout; waiting for the next scheduled 0x14");
      // Do not retry here. Periodic node-list refreshes already provide another opportunity.
      this->primary_transmit_next_(now);
      return;
    }
    if (this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED &&
        this->primary_expected_response_ == MessageType::GET_IDENTIFICATION_RESPONSE) {
      ESP_LOGD(TAG, "Primary rebind probe %u/%u got neither an identification response nor a direct ACK",
               static_cast<unsigned int>(this->primary_rebind_probe_attempts_),
               static_cast<unsigned int>(PRIMARY_REBIND_MAX_PROBES));
      this->primary_transmit_next_(now);
      return;
    }
    if (this->primary_expected_response_ == MessageType::SET_ADDRESS_RESPONSE) {
      // Do not retransmit assignment after it went on the wire. A late ACK
      // can still confirm the proposed address while node lists are running.
      this->primary_state_ = PrimaryControllerState::ADVERTISING_UNCONFIRMED;
      this->primary_last_node_list_at_ = now - PRIMARY_NODE_LIST_INTERVAL_MS;
      this->primary_publish_network_status_(false);
      ESP_LOGW(TAG, "Primary RX timeout: no matching 0xFA after %u ms; starting 0x14 without enabling HVAC commands",
               static_cast<unsigned int>(PRIMARY_RESPONSE_TIMEOUT_MS));
      return;
    }
    if (!this->primary_inflight_from_pending_ && ++this->primary_response_attempts_ < 3 &&
        this->primary_inflight_.expects_response) {
      ESP_LOGW(TAG, "Primary-mode retry %u for message 0x%02X",
               static_cast<unsigned int>(this->primary_response_attempts_),
               static_cast<unsigned int>(this->primary_inflight_.message_type));
      this->primary_inflight_.require_arbitration = true;
      this->primary_tx_queue_.push(this->primary_inflight_);
    } else if (this->primary_inflight_from_pending_ || this->primary_response_attempts_ >= 3) {
      ESP_LOGW(TAG, "Primary-mode response timeout; giving up on message 0x%02X",
               static_cast<unsigned int>(this->primary_expected_response_));
      this->primary_response_attempts_ = 0;
      if (this->primary_inflight_from_pending_ && !this->pending_messages_.empty()) {
        if (this->pending_messages_.front().packet_type == MessageType::GET_USER_MENU) {
          this->user_menu_request_pending_ = false;
          this->goodman_menu_poll_request_pending_ = false;
          this->goodman_menu_poll_next_time_ = now + GOODMAN_MENU_POLL_INTERVAL;
        }
        this->pending_messages_.pop();
        this->publish_pending_message_count_();
      }
      this->primary_inflight_from_pending_ = false;
    }
  }
  this->primary_transmit_next_(now);
}

void Comfortnet::primary_transmit_next_(uint32_t now) {
  if (this->message_queued_ != QueuedMessageType::NONE || this->primary_waiting_response_) {
    return;
  }
  if (this->primary_r2r_rx_window_ && now - this->primary_last_r2r_at_ < PRIMARY_R2R_RX_WINDOW_MS) {
    return;
  }
  this->primary_r2r_rx_window_ = false;
  // Climate/API calls can arrive during primary startup. Do not route MDI
  // commands until discovery and the furnace address-assignment ACK complete;
  // only primary startup/control-network frames are eligible before ACTIVE.
  if (this->primary_state_ != PrimaryControllerState::ACTIVE && this->primary_tx_queue_.empty()) {
    return;
  }
  if (now - this->last_read_time_ < PRIMARY_MINIMUM_SLOT_DELAY_MS || this->available() > 0) {
    return;
  }
  if (this->primary_state_ == PrimaryControllerState::ACTIVE && this->primary_r2r_due_) {
    std::vector<uint8_t> r2r_grant;
    r2r_grant.reserve(1 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE);
    r2r_grant.push_back(0x00);
    this->primary_furnace_mac_.write(r2r_grant);
    this->primary_furnace_session_.write(r2r_grant);
    this->transmit_message_(this->primary_furnace_address_, GOODMAN_PRIMARY_ADDRESS, GOODMAN_EQUIPMENT_SUBNET,
                            SendMethod::NO_ROUTE, 0, 0, this->device_type_, MessageType::REQUEST_TO_RECEIVE_RESPONSE,
                            GOODMAN_APPLICATION_PACKET_NUMBER, r2r_grant);
    return;
  }
  // Pending demand/poll transactions must not overtake an assignment or
  // node-list frame at the head of the primary queue.
  const bool front_is_network_setup = !this->primary_tx_queue_.empty() &&
      (this->primary_tx_queue_.front().message_type == MessageType::NODE_DISCOVERY ||
       this->primary_tx_queue_.front().message_type == MessageType::SET_ADDRESS ||
       this->primary_tx_queue_.front().message_type == MessageType::SET_NETWORK_NODE_LIST);
  const bool send_pending_first = this->primary_state_ == PrimaryControllerState::ACTIVE &&
      !this->pending_messages_.empty() && !front_is_network_setup &&
      (this->primary_tx_queue_.empty() || !this->primary_tx_queue_.front().expects_response);
  if (this->primary_tx_queue_.empty() && !send_pending_first) {
    return;
  }
  if (send_pending_first) {
    const PendingMessage &message = this->pending_messages_.front();
    uint16_t command_id = 0;
    if (message.packet_type == MessageType::SET_CONTROL_COMMAND && message.payload.size() >= CMD_HEADER_SIZE) {
      command_id = static_cast<uint16_t>(message.payload[0] | (message.payload[1] << 8));
    }
    ESP_LOGI(TAG, "Primary tx queued msg=0x%02X command=0x%04X route=0x%02X depth=%u",
             static_cast<unsigned int>(message.packet_type), command_id,
             static_cast<unsigned int>(message.send_param_1),
             static_cast<unsigned int>(this->pending_messages_.size()));
    const bool direct_furnace = message.send_method == SendMethod::NODE_TYPE &&
        message.send_param_1 == static_cast<uint8_t>(NodeType::GAS_FURNACE);
    this->transmit_message_(direct_furnace ? this->primary_furnace_address_ : NodeAddress::COORDINATOR,
                            GOODMAN_THERMOSTAT_ADDRESS,
                            direct_furnace ? GOODMAN_EQUIPMENT_SUBNET : GOODMAN_PRIMARY_SUBNET,
                            direct_furnace ? SendMethod::NO_ROUTE : message.send_method,
                            direct_furnace ? 0 : message.send_param_1, 0, this->device_type_, message.packet_type,
                            GOODMAN_APPLICATION_PACKET_NUMBER, message.payload);
    this->primary_expected_response_ = PACKET_RESPONSE(message.packet_type);
    this->primary_waiting_response_ = true;
    this->primary_inflight_from_pending_ = true;
    this->primary_last_tx_at_ = now;
    return;
  }

  this->primary_inflight_ = std::move(this->primary_tx_queue_.front());
  this->primary_tx_queue_.pop();
  // A queued relay command or retry must not outlive a changed request.
  const auto &frame = this->primary_inflight_;
  if (this->trial_demand_guard_ && frame.message_type == MessageType::SET_CONTROL_COMMAND &&
      frame.parameter_1 == static_cast<uint8_t>(NodeType::GAS_FURNACE) && frame.payload.size() >= 4 &&
      frame.payload[0] == static_cast<uint8_t>(CommandType::HEAT_DEMAND) && frame.payload[1] == 0 &&
      frame.payload[3] != this->primary_heat_demand_percent_ * 2) {
    return;
  }
  this->transmit_message_(this->primary_inflight_.destination, this->primary_inflight_.source,
                          this->primary_inflight_.subnet, this->primary_inflight_.method,
                          this->primary_inflight_.parameter_1, this->primary_inflight_.parameter_2,
                          this->primary_inflight_.source_type, this->primary_inflight_.message_type,
                          GOODMAN_APPLICATION_PACKET_NUMBER, this->primary_inflight_.payload,
                          this->primary_inflight_.require_arbitration);
  ESP_LOGI(TAG, "Primary TX queued msg=0x%02X dst=0x%02X src=0x%02X subnet=0x%02X",
           static_cast<unsigned int>(this->primary_inflight_.message_type),
           static_cast<unsigned int>(this->primary_inflight_.destination),
           static_cast<unsigned int>(this->primary_inflight_.source),
           static_cast<unsigned int>(this->primary_inflight_.subnet));
  this->primary_last_tx_at_ = now;
  this->primary_inflight_from_pending_ = false;
  if (this->primary_inflight_.expects_response) {
    this->primary_expected_response_ = PACKET_RESPONSE(this->primary_inflight_.message_type);
    // Arm startup reply windows only after UART TX, not when staged.
    this->primary_waiting_response_ = this->primary_inflight_.message_type != MessageType::SET_ADDRESS &&
        this->primary_inflight_.message_type != MessageType::SET_NETWORK_NODE_LIST &&
        !(this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED &&
          this->primary_inflight_.message_type == MessageType::GET_IDENTIFICATION);
  }
}

void Comfortnet::primary_handle_frame_(const uint8_t *payload, uint8_t payload_len, NodeAddress destination,
                                       NodeAddress source, Subnet subnet, SendMethod method, uint8_t parameter_1,
                                       NodeType source_type, MessageType message_type, uint8_t packet_number,
                                       uint32_t now) {
  if (subnet == GOODMAN_PRIMARY_SUBNET && source == NodeAddress::COORDINATOR &&
      (source_type == NodeType::THERMOSTAT || source_type == NodeType::NETWORK_COORDINATOR)) {
    this->primary_conflict_ = true;
    this->primary_state_ = PrimaryControllerState::CONFLICT;
    this->primary_publish_network_status_(false);
    ESP_LOGE(TAG, "Primary-mode conflict: another coordinator is present on subnet 0x01 address 0xFF");
    return;
  }
  if (source_type == NodeType::GAS_FURNACE && this->primary_r2r_rx_window_) {
    this->primary_r2r_rx_window_ = false;
  }
  if (message_type == MessageType::NODE_DISCOVERY_RESPONSE &&
      this->primary_state_ == PrimaryControllerState::DISCOVERY_SENT && this->primary_discovery_sent_ &&
      now - this->primary_discovery_tx_at_ < PRIMARY_DISCOVERY_TIMEOUT_MS &&
      destination == GOODMAN_PRIMARY_ADDRESS && subnet == Subnet::BROADCAST &&
      payload_len >= 2 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE && !this->primary_furnace_discovered_) {
    const NodeType discovered_type = static_cast<NodeType>(payload[0]);
    if (discovered_type != NodeType::GAS_FURNACE) {
      return;
    }
    memcpy(this->primary_furnace_mac_.mac, payload + 2, MAC_ADDRESS_SIZE);
    memcpy(this->primary_furnace_session_.sessionid, payload + 2 + MAC_ADDRESS_SIZE, SESSION_ID_SIZE);
    this->primary_furnace_discovered_ = true;
    this->primary_furnace_address_ = GOODMAN_FURNACE_ADDRESS;
    this->node_list_[static_cast<uint8_t>(this->primary_furnace_address_)] = NodeType::GAS_FURNACE;
    this->node_list_size_ = 2;
    memcpy(this->node_mac_list_[static_cast<uint8_t>(this->primary_furnace_address_)].mac,
           this->primary_furnace_mac_.mac, MAC_ADDRESS_SIZE);
    ESP_LOGI(TAG, "Primary RX NODE_DISCOVERY_RESPONSE (0xF9) from 0x%02X; using furnace MAC/session for assignment",
             static_cast<unsigned int>(source));
  }
  // Accept complete unassigned, assigned, or routed header pairs. Require
  // the exact assignment bytes written to the bus rather than re-parsing them.
  const bool unassigned_header = static_cast<uint8_t>(source) == 0x00 && static_cast<uint8_t>(subnet) == 0x00;
  const bool assigned_header = source == this->primary_furnace_address_ && subnet == GOODMAN_EQUIPMENT_SUBNET;
  const bool routed_header = source == NodeAddress::COORDINATOR && subnet == GOODMAN_PRIMARY_SUBNET;
  const bool valid_furnace_address_ack =
      message_type == MessageType::SET_ADDRESS_RESPONSE && destination == GOODMAN_PRIMARY_ADDRESS &&
      source_type == NodeType::GAS_FURNACE && this->primary_address_sent_ &&
      (this->primary_state_ == PrimaryControllerState::ASSIGNING_FURNACE ||
       this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED) &&
      (unassigned_header || assigned_header || routed_header) &&
      payload_len == 2 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE + 1 &&
      payload_len == this->primary_sent_assignment_payload_.size() &&
      std::memcmp(payload, this->primary_sent_assignment_payload_.data(), payload_len) == 0;
  const bool advertising = this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED;
  const bool confirming_existing = advertising && !this->primary_address_sent_ && this->primary_waiting_response_ &&
      this->primary_expected_response_ == MessageType::GET_IDENTIFICATION_RESPONSE;
  const bool direct_furnace_reply = destination == GOODMAN_THERMOSTAT_ADDRESS && assigned_header &&
      method == SendMethod::NO_ROUTE && source_type == NodeType::GAS_FURNACE;
  if (this->primary_active() && direct_furnace_reply && message_type == MessageType::GET_STATUS_RESPONSE) {
    auto &status = this->primary_furnace_status_;
    ++status.sequence;
    status.at = now;
    status.valid = false;
    const uint8_t *board = nullptr;
    // Consume the whole MDI payload; reject truncation and ambiguous duplicate DBID 0.
    for (size_t i = 0; i < payload_len;) {
      if (payload_len - i < 2) return;
      const auto tag = payload[i++];
      const auto len = payload[i++];
      if (len > payload_len - i) return;
      if (tag == 0) {
        if (board != nullptr || len != 22) return;
        board = payload + i;
      }
      i += len;
    }
    if (board != nullptr && board[2] <= 200 && board[15] <= 200 && board[16] <= 200) {
      status.valid = true;
      status.fault = board[0] != 0 || board[1] != 0;
      // Manual fan demand (not automatic blower operation), plus other calls.
      status.competing = board[3] || board[5] || board[8] || board[9] || board[10] || board[11] ||
                         board[12] || board[16] || board[20] || board[21];
      status.heat_requested = board[2];
      status.heat_actual = board[15];
      status.cool_actual = board[16];
    }
  }
  // A direct dataflow ACK carries one ACK byte, then MAC and session ID.
  // It acknowledges the request; it is not the application's response data.
  const bool dataflow_envelope = PACKET_IS_DATAFLOW(packet_number) &&
      payload_len == 1 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE;
  const bool dataflow_ack = dataflow_envelope && payload[ACK_POS] == R2R_ACK;
  const bool direct_dataflow_ack = direct_furnace_reply && dataflow_ack;
  const bool valid_identification = confirming_existing && direct_furnace_reply &&
      ((message_type == MessageType::GET_IDENTIFICATION_RESPONSE && payload_len > 0) ||
       (message_type == MessageType::GET_IDENTIFICATION && direct_dataflow_ack));
  const bool node_list_dataflow_ack = message_type == MessageType::SET_NETWORK_NODE_LIST && dataflow_ack;
  const bool valid_node_list_reply =
      (message_type == MessageType::SET_NETWORK_NODE_LIST_RESPONSE || node_list_dataflow_ack) &&
      this->primary_waiting_response_ &&
      this->primary_expected_response_ == MessageType::SET_NETWORK_NODE_LIST_RESPONSE &&
      destination == GOODMAN_PRIMARY_ADDRESS && assigned_header && method == SendMethod::NO_ROUTE &&
      source_type == NodeType::GAS_FURNACE;
  if (valid_node_list_reply) {
    this->primary_waiting_response_ = false;
    this->primary_last_node_list_ack_at_ = now;
    if (node_list_dataflow_ack) {
      std::memcpy(this->primary_furnace_mac_.mac, payload + 1, MAC_ADDRESS_SIZE);
      std::memcpy(this->primary_furnace_session_.sessionid, payload + 1 + MAC_ADDRESS_SIZE, SESSION_ID_SIZE);
      this->node_mac_list_[static_cast<uint8_t>(source)] = this->primary_furnace_mac_;
    }
    if (advertising || this->primary_state_ == PrimaryControllerState::ADMITTING_FURNACE) {
      this->node_list_[static_cast<uint8_t>(this->primary_furnace_address_)] = NodeType::GAS_FURNACE;
      this->node_list_size_ = 2;
      this->primary_state_ = PrimaryControllerState::ACTIVE;
      this->primary_last_r2r_at_ = now - PRIMARY_NODE_LIST_INTERVAL_MS;
      this->primary_last_demand_at_ = now - PRIMARY_DEMAND_INTERVAL_MS;
      this->primary_last_status_at_ = now - PRIMARY_STATUS_INTERVAL_MS;
      this->queue_primary_routed_(NodeType::GAS_FURNACE, MessageType::GET_IDENTIFICATION, {});
      this->queue_primary_routed_(NodeType::GAS_FURNACE, MessageType::GET_CONFIGURATION, {});
      this->primary_publish_network_status_(true);
      ESP_LOGI(TAG, "Primary RX %s: furnace node list acknowledged; HVAC bus ready",
               node_list_dataflow_ack ? "direct 0x14 ACK" : "0x94");
    }
    return;
  }
  if (valid_furnace_address_ack || valid_identification) {
    this->primary_waiting_response_ = false;
    this->primary_inflight_from_pending_ = false;
    this->primary_response_attempts_ = 0;
    this->primary_state_ = PrimaryControllerState::ADMITTING_FURNACE;
    this->primary_last_node_list_at_ = now - PRIMARY_NODE_LIST_INTERVAL_MS;
    if (valid_identification) {
      this->node_list_[static_cast<uint8_t>(this->primary_furnace_address_)] = NodeType::GAS_FURNACE;
      this->node_list_size_ = 2;
      if (message_type == MessageType::GET_IDENTIFICATION) {
        std::memcpy(this->primary_furnace_mac_.mac, payload + 1, MAC_ADDRESS_SIZE);
        std::memcpy(this->primary_furnace_session_.sessionid, payload + 1 + MAC_ADDRESS_SIZE, SESSION_ID_SIZE);
        this->node_mac_list_[static_cast<uint8_t>(this->primary_furnace_address_)] = this->primary_furnace_mac_;
      }
    }
    ESP_LOGI(TAG, "Primary RX %s: furnace reachable; awaiting unicast node-list acknowledgement",
             !valid_identification ? "SET_ADDRESS_RESPONSE (0xFA)" :
             (message_type == MessageType::GET_IDENTIFICATION ? "direct GET_IDENTIFICATION ACK (0x0E)" :
                                                               "GET_IDENTIFICATION_RESPONSE (0x8E)"));
  } else if (message_type == MessageType::SET_ADDRESS_RESPONSE && this->primary_address_sent_ &&
             this->primary_state_ != PrimaryControllerState::ACTIVE) {
    ESP_LOGW(TAG, "Primary ignored non-matching 0xFA: src=0x%02X dst=0x%02X subnet=0x%02X len=%u",
             static_cast<unsigned int>(source), static_cast<unsigned int>(destination),
             static_cast<unsigned int>(subnet), static_cast<unsigned int>(payload_len));
  } else if (!confirming_existing && message_type != MessageType::SET_ADDRESS_RESPONSE &&
             this->primary_expected_response_ != MessageType::SET_NETWORK_NODE_LIST_RESPONSE &&
             this->primary_waiting_response_ &&
             destination == GOODMAN_THERMOSTAT_ADDRESS) {
    const PendingMessage *pending = this->primary_inflight_from_pending_ && !this->pending_messages_.empty()
        ? &this->pending_messages_.front() : nullptr;
    const auto request_type = pending != nullptr ? pending->packet_type : this->primary_inflight_.message_type;
    const bool direct_request = pending != nullptr
        ? pending->send_method == SendMethod::NODE_TYPE &&
              pending->send_param_1 == static_cast<uint8_t>(NodeType::GAS_FURNACE)
        : (this->primary_inflight_.method == SendMethod::NO_ROUTE ||
           this->primary_inflight_.method == SendMethod::NODE_TYPE) &&
              this->primary_inflight_.subnet == GOODMAN_EQUIPMENT_SUBNET;
    const bool routed_furnace_reply = destination == GOODMAN_THERMOSTAT_ADDRESS &&
        (assigned_header || (source == NodeAddress::BROADCAST && subnet == GOODMAN_EQUIPMENT_SUBNET)) &&
        method == SendMethod::NODE_TYPE && source_type == NodeType::GAS_FURNACE;
    const bool matching_response = request_type != MessageType::REQUEST_TO_RECEIVE_RESPONSE &&
        message_type == this->primary_expected_response_;
    const bool matching_direct_ack = direct_request && direct_dataflow_ack && message_type == request_type;
    if ((direct_request && !direct_furnace_reply && !routed_furnace_reply) || (!matching_response && !matching_direct_ack)) {
      return;
    }
    if (pending != nullptr && request_type == MessageType::GET_USER_MENU && !matching_direct_ack &&
        (payload_len < USER_MENU_REQUEST_SIZE || pending->payload.size() != USER_MENU_REQUEST_SIZE ||
         std::memcmp(payload, pending->payload.data(), USER_MENU_REQUEST_SIZE - 1) != 0)) {
      return;
    }
    this->primary_waiting_response_ = false;
    this->primary_response_attempts_ = 0;
    if (matching_direct_ack && (request_type == MessageType::SET_CONTROL_COMMAND ||
                               request_type == MessageType::GET_STATUS ||
                               request_type == MessageType::GET_CONFIGURATION ||
                               request_type == MessageType::GET_IDENTIFICATION ||
                               request_type == MessageType::GET_SENSOR_DATA ||
                               request_type == MessageType::GET_USER_MENU)) {
      this->primary_r2r_due_ = true;
      ESP_LOGD(TAG, "Primary direct command/read 0x%02X acknowledged; scheduling an R2R receive slot",
               static_cast<unsigned int>(request_type));
    }
    if (pending != nullptr) {
      ESP_LOGI(TAG, "Primary-mode response 0x%02X completed queued request 0x%02X",
               static_cast<unsigned int>(message_type),
               static_cast<unsigned int>(this->pending_messages_.front().packet_type));
      if (request_type == MessageType::GET_USER_MENU) {
        this->user_menu_request_pending_ = false;
        if (this->goodman_menu_poll_request_pending_) {
          this->goodman_menu_poll_request_pending_ = false;
          this->goodman_menu_poll_index_ = static_cast<uint8_t>(
              (this->goodman_menu_poll_index_ + 1) % GOODMAN_MENU_POLL_SELECTORS.size());
          this->goodman_menu_poll_next_time_ = now + GOODMAN_MENU_POLL_INTERVAL;
        }
      }
      this->pending_messages_.pop();
      this->publish_pending_message_count_();
    }
    this->primary_inflight_from_pending_ = false;
  }
  if (message_type == MessageType::REQUEST_TO_RECEIVE_RESPONSE && dataflow_ack && assigned_header &&
      method == SendMethod::NO_ROUTE && source_type == NodeType::GAS_FURNACE &&
      (destination == GOODMAN_THERMOSTAT_ADDRESS ||
       (destination == GOODMAN_PRIMARY_ADDRESS && this->primary_r2r_rx_window_))) {
    this->last_r2r_time_ = now;
  }
  (void) parameter_1;
}

void Comfortnet::set_manufacturer_id(uint16_t manufacturer_id) {
  if (this->manufacturer_id_ == manufacturer_id) {
    return;
  }
  this->manufacturer_id_ = manufacturer_id;
  this->goodman_menu_poll_enabled_ = manufacturer_id == GOODMAN_MANUFACTURER_ID;
  this->goodman_menu_poll_index_ = 0;
  this->goodman_menu_poll_next_time_ = 0;
  this->goodman_menu_poll_request_pending_ = false;
  if (!this->goodman_menu_poll_enabled_) {
    ESP_LOGI(TAG, "Manufacturer ID 0x%04X: Goodman menu polling disabled", manufacturer_id);
    return;
  }
  ESP_LOGI(TAG, "Goodman manufacturer ID 0x%04X detected; enabling targeted read-only menu polling",
           manufacturer_id);
}

void Comfortnet::publish_pending_message_count_() {
  call_listener_(DATA_KEY_PENDING_MESSAGE_COUNT,
                 (struct ComfortnetData) {device_type_, ComfortnetData::DataType::FLOAT,
                                          static_cast<float>(pending_messages_.size())});
}

void Comfortnet::publish_user_menu_response_() {
  if (!this->goodman_menu_poll_request_pending_) {
    call_listener_(DATA_KEY_USER_MENU_RESPONSE,
                   ComfortnetData(this->device_type_, ComfortnetData::DataType::STRING,
                                  this->last_user_menu_response_));
  }
}

void Comfortnet::publish_goodman_menu_values_(uint8_t menu_file, uint8_t main_menu, uint8_t sub_menu,
                                               const uint8_t *data, uint8_t data_len) {
  if (this->manufacturer_id_ != GOODMAN_MANUFACTURER_ID || menu_file != 0x01) {
    return;
  }

  const std::string display = format_user_menu_display_(data, data_len);
  auto publish_text = [this](const char *key, const std::string &value) {
    if (!value.empty()) {
      call_listener_(key, ComfortnetData(this->device_type_, ComfortnetData::DataType::STRING, value));
    }
  };
  auto publish_number = [this](const char *key, const std::string &value) {
    float parsed = 0.0f;
    if (parse_menu_number_(value, &parsed)) {
      call_listener_(key, ComfortnetData(this->device_type_, ComfortnetData::DataType::FLOAT, parsed));
    }
  };

  if (main_menu == 0x00 && sub_menu == 0x00) {
    publish_text("GOODMAN_MENU_ROOT", display);
    return;
  }
  if (main_menu == 0x01 && sub_menu >= 0x0B && sub_menu <= 0x0D) {
    const char *key = sub_menu == 0x0B ? "GOODMAN_MENU_MODEL_NUMBER_RAW"
                       : sub_menu == 0x0C ? "GOODMAN_MENU_SERIAL_NUMBER_RAW"
                                          : "GOODMAN_MENU_SOFTWARE_VERSION_RAW";
    const char *label = sub_menu == 0x0B ? "MOD NUM" : sub_menu == 0x0C ? "SER NUM" : "SOFTWARE";
    const std::string value = menu_value_after_label_(display, label);
    if (value == "0456789012345") {
      ESP_LOGW(TAG, "%s menu page returned the observed placeholder value; not publishing it", label);
    } else {
      publish_text(key, value);
    }
    return;
  }
  if (main_menu == 0x02 && sub_menu == 0x00) {
    publish_text("GOODMAN_FAULT_HISTORY", display);
    for (uint8_t slot = 1; slot <= 6; slot++) {
      const std::string label = "FAULT " + std::to_string(slot) + " ";
      const size_t label_pos = display.find(label);
      if (label_pos == std::string::npos) {
        continue;
      }
      const size_t line_end = display.find('\n', label_pos);
      const size_t value_pos = label_pos + label.size();
      publish_text(("GOODMAN_FAULT_SLOT_" + std::to_string(slot)).c_str(),
                   trim_copy_(display.substr(value_pos, line_end == std::string::npos ? std::string::npos
                                                                                       : line_end - value_pos)));
    }
    const size_t clear_pos = display.find("CLR");
    if (clear_pos != std::string::npos) {
      const size_t line_end = display.find('\n', clear_pos);
      publish_text("GOODMAN_CLEAR_FAULT_OPTIONS",
                   trim_copy_(display.substr(clear_pos, line_end == std::string::npos ? std::string::npos
                                                                                     : line_end - clear_pos)));
    }
    return;
  }
  if (main_menu == 0x04 && sub_menu == 0x00) {
    const auto selected = decode_selected_menu_values_(data, data_len);
    const auto publish_selected_number = [&](const char *label, const char *key) {
      const auto it = selected.find(label);
      if (it != selected.end()) {
        publish_number(key, it->second);
      }
    };
    publish_selected_number("HT TRM", "GOODMAN_HEAT_TRIM_PERCENT");
    publish_selected_number("HT ON", "GOODMAN_HEAT_ON_DELAY");
    publish_selected_number("HT OFF", "GOODMAN_HEAT_OFF_DELAY");
    publish_selected_number("HT ADJ", "GOODMAN_HEAT_ADJUSTMENT");
    return;
  }
  if (main_menu == 0x02 && sub_menu == 0x0F) {
    publish_text("GOODMAN_MODE_RAW", menu_value_after_label_(display, "MODE"));
    return;
  }
  if (main_menu == 0x02 && sub_menu == 0x10) {
    publish_text("GOODMAN_CFM_RAW", menu_value_after_label_(display, "CFM"));
    return;
  }
  if (main_menu == 0x06 && sub_menu == 0x00) {
    const auto selected = decode_selected_menu_values_(data, data_len);
    const auto publish_selected_number = [&](const char *label, const char *key) {
      const auto it = selected.find(label);
      if (it != selected.end()) {
        publish_number(key, it->second);
      }
    };
    publish_selected_number("CL KBTU", "GOODMAN_COOLING_CAPACITY_KBTU");
    publish_selected_number("CL TRM", "GOODMAN_COOLING_TRIM_PERCENT");
    publish_selected_number("CL ON", "GOODMAN_COOLING_ON_DELAY");
    publish_selected_number("CL OFF", "GOODMAN_COOLING_OFF_DELAY");
    const auto profile = selected.find("CL PRFL");
    if (profile != selected.end()) {
      publish_text("GOODMAN_COOLING_PROFILE", profile->second);
    }
  }
}

bool Comfortnet::get_user_menu(uint8_t menu_file, uint8_t main_menu, uint8_t sub_menu, uint16_t fetch_offset,
                               uint8_t max_return_bytes) {
  if (this->node_id_ == static_cast<NodeAddress>(0) ||
      (this->primary_mode_ && this->primary_state_ != PrimaryControllerState::ACTIVE)) {
    ESP_LOGW(TAG, "Cannot request user menu while not joined to the ClimateTalk network");
    return false;
  }
  if (max_return_bytes == 0 || max_return_bytes > MAX_PAYLOAD_SIZE - USER_MENU_REQUEST_SIZE) {
    ESP_LOGW(TAG, "User-menu max_return_bytes must be in 1..%u", MAX_PAYLOAD_SIZE - USER_MENU_REQUEST_SIZE);
    return false;
  }
  if (this->user_menu_request_pending_) {
    ESP_LOGW(TAG, "GET_USER_MENU request already pending; wait for its response before issuing another");
    return false;
  }
  std::vector<uint8_t> request{menu_file, main_menu, sub_menu, static_cast<uint8_t>(fetch_offset & 0xFF),
                               static_cast<uint8_t>((fetch_offset >> 8) & 0xFF), max_return_bytes};
  queue_message(PendingMessageToType(NodeType::GAS_FURNACE, MessageType::GET_USER_MENU, std::move(request)));
  this->user_menu_request_pending_ = true;
  ESP_LOGI(TAG,
           "Queued GET_USER_MENU read (0x41): menu_file=0x%02X main=0x%02X sub=0x%02X offset=0x%04X "
           "max_return=%u",
           menu_file, main_menu, sub_menu, fetch_offset, max_return_bytes);
  return true;
}

void Comfortnet::queue_next_goodman_menu_poll_(uint32_t now) {
  if (!this->goodman_menu_poll_enabled_ || this->manufacturer_id_ != GOODMAN_MANUFACTURER_ID ||
      this->user_menu_request_pending_ || this->node_id_ == static_cast<NodeAddress>(0) ||
      !this->pending_messages_.empty() || (this->polling_due_ && !this->polling_queue_.empty()) ||
      static_cast<int32_t>(now - this->goodman_menu_poll_next_time_) < 0) {
    return;
  }
  const auto &selector = GOODMAN_MENU_POLL_SELECTORS[this->goodman_menu_poll_index_];
  const std::vector<uint8_t> request{selector.menu_file, selector.main_menu, selector.sub_menu, 0x00, 0x00, 0xEA};
  queue_message(PendingMessageToType(NodeType::GAS_FURNACE, MessageType::GET_USER_MENU, request));
  this->user_menu_request_pending_ = true;
  this->goodman_menu_poll_request_pending_ = true;
  ESP_LOGD(TAG, "Queued Goodman menu poll %u/%u file=0x%02X main=0x%02X sub=0x%02X",
           static_cast<unsigned int>(this->goodman_menu_poll_index_ + 1),
           static_cast<unsigned int>(GOODMAN_MENU_POLL_SELECTORS.size()), selector.menu_file, selector.main_menu,
           selector.sub_menu);
}

bool Comfortnet::get_next_user_menu_page(uint8_t max_return_bytes) {
  if (!this->last_user_menu_response_valid_ || this->last_user_menu_data_len_ == 0) {
    ESP_LOGW(TAG, "Cannot advance GET_USER_MENU: no non-empty response page is available");
    return false;
  }
  const uint32_t next_offset = static_cast<uint32_t>(this->last_user_menu_offset_) + this->last_user_menu_data_len_;
  if (next_offset > UINT16_MAX) {
    ESP_LOGW(TAG, "Cannot advance GET_USER_MENU: next fetch offset exceeds 16-bit range");
    return false;
  }
  return this->get_user_menu(this->last_user_menu_file_, this->last_user_menu_main_, this->last_user_menu_sub_,
                             static_cast<uint16_t>(next_offset), max_return_bytes);
}

void Comfortnet::log_unknown_furnace_mdi_(MessageType message_type, const uint8_t *payload, uint8_t payload_len) {
  const MessageType request_type = PACKET_REQUEST(message_type);
  if (request_type != MessageType::GET_CONFIGURATION && request_type != MessageType::GET_STATUS &&
      request_type != MessageType::GET_SENSOR_DATA) {
    return;
  }

  uint16_t offset = 0;
  while (offset < payload_len) {
    const uint16_t remaining = payload_len - offset;
    if (remaining < 2) {
      char trailing_hex[3 * MAX_PAYLOAD_SIZE + 1];
      esphome::format_hex_pretty_to(trailing_hex, sizeof(trailing_hex), payload + offset, remaining, '.');
      ESP_LOGW(TAG, "Furnace MDI response 0x%02X has %u trailing byte(s) without a DBID/length: %s",
               static_cast<unsigned int>(message_type), static_cast<unsigned int>(remaining), trailing_hex);
      return;
    }

    const uint8_t dbid = payload[offset++];
    const uint8_t data_len = payload[offset++];
    const uint16_t available = payload_len - offset;
    const uint8_t *item_data = payload + offset;
    char value_hex[3 * MAX_PAYLOAD_SIZE + 1];
    const uint8_t value_len = static_cast<uint8_t>(std::min<uint16_t>(data_len, available));
    esphome::format_hex_pretty_to(value_hex, sizeof(value_hex), item_data, value_len, '.');

    if (data_len > available) {
      ESP_LOGW(TAG,
               "Malformed furnace MDI response 0x%02X: %s=0x%02X declares %u value byte(s), only %u remain; value=%s",
               static_cast<unsigned int>(message_type),
               request_type == MessageType::GET_CONFIGURATION ? "record_id" : "DBID", dbid, data_len,
               static_cast<unsigned int>(available), value_hex);
      return;
    }

    bool known_item = false;
    int expected_length = -1;
    bool known_value = true;
    if (request_type == MessageType::GET_CONFIGURATION) {
      switch (dbid) {
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x04:
        case 0x06:
        case 0x09:
        case 0x0A:
        case 0x0B:
        case 0x0C:
        case 0x0D:
        case 0x0E:
        case 0x0F:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x18:
          known_item = true;
          expected_length = 1;
          break;
        case 0x07:
        case 0x08:
        case 0x14:
          known_item = true;
          expected_length = 2;
          break;
        default:
          break;
      }
      if (known_item && data_len == expected_length) {
        switch (dbid) {
          case 0x02:
            known_value = item_data[0] == 1 || item_data[0] == 2 || item_data[0] == 100;
            break;
          case 0x03:
            known_value = item_data[0] == 1 || item_data[0] == 2;
            break;
          case 0x04:
            known_value = item_data[0] <= 3;
            break;
          case 0x06:
            known_value = item_data[0] <= 2;
            break;
          case 0x09:
            known_value = item_data[0] <= 3;
            break;
          case 0x0A:
          case 0x0B: {
            const int8_t trim = static_cast<int8_t>(item_data[0]);
            known_value = trim >= -15 && trim <= 15 && trim % 5 == 0;
            break;
          }
          case 0x11:
            known_value = item_data[0] <= 1;
            break;
          case 0x12:
            known_value = item_data[0] <= 2;
            break;
          case 0x10:
            known_value = item_data[0] >= 25 && item_data[0] <= 100;
            break;
          default:
            break;
        }
      }
    } else {
      if (request_type == MessageType::GET_STATUS && dbid == 0x00) {
        // The standard furnace status block contains 22 bytes of positional status items.
        known_item = true;
        expected_length = 22;
      } else {
        switch (dbid) {
          case 0x00:  // Existing furnace sensor MDI uses zero-based return-air/supply-air IDs.
          case 0x01:
          case 0x02:
          case 0x03:
          case 0x04:
          case 0x05:
          case 0x0A:
          case 0x0B:
          case 0x0C:
          case 0x0D:
          case 0x0E:
          case 0x0F:
          case 0x10:
          case 0x15:
          case 0x16:
            known_item = true;
            expected_length = 2;
            break;
          case 0x12:
          case 0x20:
          case 0x21:
            known_item = true;
            expected_length = 1;
            break;
          default:
            break;
        }
        if (request_type == MessageType::GET_SENSOR_DATA && known_item && data_len == expected_length) {
          if (dbid == 0x20) {
            known_value = item_data[0] <= 0x03;
          } else if (dbid == 0x21) {
            known_value = (item_data[0] & 0xFC) == 0;
          }
        }
      }
    }

    if (!known_item) {
      ESP_LOGI(TAG, "Unknown furnace %s %s=0x%02X len=%u value=%s",
               request_type == MessageType::GET_CONFIGURATION ? "configuration" :
               request_type == MessageType::GET_STATUS ? "status" : "sensor",
               request_type == MessageType::GET_CONFIGURATION ? "record_id" : "DBID", dbid, data_len, value_hex);
    } else if (data_len != expected_length) {
      ESP_LOGI(TAG, "Unexpected furnace %s %s=0x%02X length=%u (known length=%d) value=%s",
               request_type == MessageType::GET_CONFIGURATION ? "configuration" :
               request_type == MessageType::GET_STATUS ? "status" : "sensor",
               request_type == MessageType::GET_CONFIGURATION ? "record_id" : "DBID", dbid, data_len,
               expected_length, value_hex);
    } else if (!known_value) {
      ESP_LOGI(TAG, "Unknown furnace configuration record_id=0x%02X value=%s", dbid, value_hex);
    }
    offset += data_len;
  }
}

bool Comfortnet::queue_control_command_(NodeType target_type, CommandType command,
                                        const std::vector<uint8_t> &command_data) {
  if (this->primary_mode_ && this->primary_state_ != PrimaryControllerState::ACTIVE) {
    ESP_LOGD(TAG, "Primary-mode supplemental control command rejected until furnace assignment is confirmed");
    return false;
  }
  if (node_id_ == static_cast<NodeAddress>(0)) {
    ESP_LOGW(TAG, "Cannot send control command while not joined to the ClimateTalk network");
    return false;
  }
  if (command_data.size() + 2 > MAX_PAYLOAD_SIZE) {
    ESP_LOGW(TAG, "Control command payload is too large");
    return false;
  }

  std::vector<uint8_t> payload;
  payload.reserve(command_data.size() + 2);
  const uint16_t command_id = static_cast<uint16_t>(command);
  payload.push_back(static_cast<uint8_t>(command_id & 0xFF));
  payload.push_back(static_cast<uint8_t>((command_id >> 8) & 0xFF));
  payload.insert(payload.end(), command_data.begin(), command_data.end());
  queue_message(PendingMessageToType(target_type, MessageType::SET_CONTROL_COMMAND, std::move(payload)));
  const PendingMessage &queued = pending_messages_.back();
  char payload_hex[3 * MAX_PAYLOAD_SIZE + 1];
  esphome::format_hex_pretty_to(payload_hex, sizeof(payload_hex), queued.payload.data(), queued.payload.size(), '.');
  ESP_LOGI(TAG,
           "Queued command=0x%04X target_type=0x%02X msg=0x%02X method=0x%02X route=0x%02X queue_depth=%u payload=%s",
           command_id, static_cast<unsigned int>(target_type), static_cast<unsigned int>(queued.packet_type),
           static_cast<unsigned int>(queued.send_method), queued.send_param_1,
           static_cast<unsigned int>(pending_messages_.size()), payload_hex);
  return true;
}

bool Comfortnet::queue_next_poll_(uint32_t now, bool allow_queued_messages) {
  if (!polling_due_ || poll_request_pending_ || (!allow_queued_messages && !pending_messages_.empty()) ||
      polling_queue_.empty()) {
    return false;
  }

  const PollQueueEntry &dev = polling_queue_.front();
  if (dev.poll_message != MessageType::GET_STATUS && dev.poll_message != MessageType::GET_SENSOR_DATA &&
      dev.poll_message != MessageType::GET_IDENTIFICATION && dev.poll_message != MessageType::GET_CONFIGURATION) {
    ESP_LOGW(TAG, "Unable to handle poll request for message type 0x%02X to node type 0x%02X",
             static_cast<unsigned int>(dev.poll_message), static_cast<unsigned int>(dev.node_type));
    polling_queue_.erase(polling_queue_.begin());
    return false;
  }

  pending_messages_.push((struct PendingMessageToType) {dev.node_type, dev.poll_message, {}});
  polling_due_ = false;
  poll_request_pending_ = true;
  pending_poll_message_ = dev.poll_message;
  pending_poll_node_type_ = dev.node_type;
  last_poll_enqueue_time_ = now;
  publish_pending_message_count_();
  return true;
}

bool Comfortnet::thermostat_set_heat_setpoint(int32_t temperature_f) {
  if (temperature_f < 40 || temperature_f > 100) {
    ESP_LOGW(TAG, "Heat setpoint must be between 40 and 100 degrees Fahrenheit");
    return false;
  }
  return queue_control_command_(NodeType::THERMOSTAT, CommandType::HEAT_SET_POINT_TEMPERATURE_MODIFY,
                                {static_cast<uint8_t>(temperature_f)});
}

bool Comfortnet::thermostat_set_cool_setpoint(int32_t temperature_f) {
  if (temperature_f < 40 || temperature_f > 100) {
    ESP_LOGW(TAG, "Cool setpoint must be between 40 and 100 degrees Fahrenheit");
    return false;
  }
  return queue_control_command_(NodeType::THERMOSTAT, CommandType::COOL_SET_POINT_TEMPERATURE_MODIFY,
                                {static_cast<uint8_t>(temperature_f)});
}

bool Comfortnet::thermostat_set_system_mode(int32_t mode) {
  if (mode < 0 || mode > 4) {
    ESP_LOGW(TAG, "System mode must be 0=off, 1=cool, 2=auto, 3=heat, or 4=backup heat");
    return false;
  }
  return queue_control_command_(NodeType::THERMOSTAT, CommandType::SYSTEM_SWITCH_MODIFY,
                                {static_cast<uint8_t>(mode)});
}

bool Comfortnet::thermostat_set_fan_key(int32_t state, int32_t demand) {
  if (state < 0 || state > 1) {
    ESP_LOGW(TAG, "Fan key state must be 0=auto or 1=manual");
    return false;
  }
  std::vector<uint8_t> command_data{static_cast<uint8_t>(state)};
  if (state == 1) {
    if (demand < 0 || demand > 255) {
      ESP_LOGW(TAG, "Manual fan demand must fit in one byte (0-255)");
      return false;
    }
    command_data.push_back(static_cast<uint8_t>(demand));
  }
  return queue_control_command_(NodeType::THERMOSTAT, CommandType::FAN_KEY_SELECTION, command_data);
}

bool Comfortnet::thermostat_set_hold_override(bool enabled) {
  return queue_control_command_(NodeType::THERMOSTAT, CommandType::HOLD_OVERRIDE,
                                {static_cast<uint8_t>(enabled ? 1 : 0)});
}

bool Comfortnet::furnace_set_demand(CommandType command, int32_t demand_percent, int32_t duration_minutes) {
  if (command != CommandType::HEAT_DEMAND && command != CommandType::COOL_DEMAND &&
      command != CommandType::BACK_UP_HEAT_DEMAND && command != CommandType::DEFROST_HEAT_DEMAND &&
      command != CommandType::AUX_HEAT_DEMAND && command != CommandType::DEHUMIDIFICATION_DEMAND) {
    ESP_LOGW(TAG, "Unsupported furnace demand command 0x%04X", static_cast<unsigned int>(command));
    return false;
  }
  if (demand_percent < 0 || demand_percent > 100 || duration_minutes < 1 || duration_minutes > 15) {
    ESP_LOGW(TAG, "Furnace demand requires 0-100 percent and a 1-15 minute refresh duration");
    return false;
  }
  if (this->primary_mode_) {
    switch (command) {
      case CommandType::HEAT_DEMAND:
        this->primary_heat_demand_percent_ = demand_percent;
        break;
      case CommandType::COOL_DEMAND:
        this->primary_cool_demand_percent_ = demand_percent;
        break;
      case CommandType::AUX_HEAT_DEMAND:
      case CommandType::BACK_UP_HEAT_DEMAND:
        this->primary_aux_heat_demand_percent_ = demand_percent;
        break;
      default:
        // Keep non-thermostat supplemental demands on the normal command path.
        return queue_control_command_(NodeType::GAS_FURNACE, command,
                                      {static_cast<uint8_t>(duration_minutes << 4),
                                       static_cast<uint8_t>(demand_percent * 2)});
    }
    return true;
  }
  // The demand timer uses its high nibble for minutes; the demand byte is in half-percent units.
  return queue_control_command_(NodeType::GAS_FURNACE, command,
                                {static_cast<uint8_t>(duration_minutes << 4),
                                 static_cast<uint8_t>(demand_percent * 2)});
}

bool Comfortnet::furnace_set_fan_demand(int32_t mode, int32_t demand_percent, int32_t duration_minutes) {
  if (mode < 0 || mode > 5 || demand_percent < 0 || demand_percent > 100 || duration_minutes < 1 ||
      duration_minutes > 15) {
    ESP_LOGW(TAG, "Fan demand requires mode 0-5, demand 0-100 percent, and duration 1-15 minutes");
    return false;
  }
  if (this->primary_mode_) {
    this->primary_fan_mode_ = mode;
    this->primary_fan_demand_percent_ = demand_percent;
    return true;
  }
  return queue_control_command_(NodeType::GAS_FURNACE, CommandType::FAN_DEMAND,
                                {static_cast<uint8_t>(duration_minutes << 4), static_cast<uint8_t>(mode),
                                 static_cast<uint8_t>(demand_percent * 2)});
}

void Comfortnet::setup() {
  if (flow_control_pin_ != nullptr) {
    flow_control_pin_->setup();
  }
  mac_address_.setRandom();
  if (this->primary_mode_) {
    // The experiment advertises thermostat equipment identity. This does not
    // alter the default/client role when primary_mode is disabled.
    this->device_type_ = NodeType::THERMOSTAT;
#ifdef ARDUINO
    const uint32_t now = millis();
#else
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
#endif
    this->primary_setup_(now);
  }
}

void Comfortnet::reconnect() {
  ESP_LOGI(TAG, "Reconnect requested; resetting ClimateTalk network session");
  this->disconnect_();
  if (this->primary_mode_) {
#ifdef ARDUINO
    const uint32_t now = millis();
#else
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
#endif
    this->primary_setup_(now);
    return;
  }
  ESP_LOGI(TAG, "Waiting for a network discovery broadcast to rejoin");
}

void Comfortnet::dump_config() {
  ESP_LOGCONFIG(TAG, "ComfortNet:");
  LOG_PIN("  Flow Control Pin: ", this->flow_control_pin_);
  ESP_LOGCONFIG(TAG, "  MAC: %02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x", mac_address_.mac[0], mac_address_.mac[1],
                mac_address_.mac[2], mac_address_.mac[3], mac_address_.mac[4], mac_address_.mac[5], mac_address_.mac[6],
                mac_address_.mac[7]);
  ESP_LOGCONFIG(TAG, "  Device Type: %02x", static_cast<unsigned int>(device_type_));
  ESP_LOGCONFIG(TAG, "  Primary Controller Mode: %s", this->primary_mode_ ? "enabled (experimental)" : "disabled");
  if (this->primary_mode_) {
    ESP_LOGCONFIG(TAG, "  Primary startup: %u ms listen-only; one 0x7A transmission; 0x14 interval %u ms",
                  static_cast<unsigned int>(PRIMARY_PROBE_MS), static_cast<unsigned int>(PRIMARY_NODE_LIST_INTERVAL_MS));
  }
}

uint16_t Comfortnet::calculate_crc_(const uint8_t *data, uint8_t data_len) {
  uint8_t sum1 = 0xAA;  // Fletcher seed
  uint8_t sum2 = 0;

  for (short i = 0; i < data_len; i++) {
    sum1 = (sum1 + data[i]) % 0xFF;
    sum2 = (sum2 + sum1) % 0xFF;
  }

  uint8_t tmp = 0xFF - ((sum1 + sum2) % 0xFF);
  return (static_cast<uint16_t>(tmp) << 8) | static_cast<uint16_t>(0xFF - ((sum1 + tmp) % 0xFF));
}

/**
 * Defined in ClimateTalk Alliance CT2.0 CT-485 Networking Specification Revision 01
 * 11.1 Slot Delay
 */
#define MINIMUM_SLOT_DELAY \
  100  // Additionally, bus must be silent for at least 100ms before we can speak (Networking Specification 9.5)
#define MAXIMUM_SLOT_DELAY 2500

uint32_t Comfortnet::generate_slot_delay_() {
#ifdef ARDUINO
  return random(MINIMUM_SLOT_DELAY, MAXIMUM_SLOT_DELAY);
#else
  return (esp_random() % (MAXIMUM_SLOT_DELAY - MINIMUM_SLOT_DELAY + 1)) + MINIMUM_SLOT_DELAY;
#endif
}

void Comfortnet::set_node_list_(const uint8_t *data, uint8_t data_len) {
  for (uint8_t i = 0; i < data_len; i++) {
    node_list_[i] = static_cast<NodeType>(data[i]);
  }
  node_list_size_ = data_len;
}

void Comfortnet::handle_message_(bool is_tx, uint32_t now) {
  const uint8_t *data = is_tx ? tx_message_.data() : rx_message_.data();

  NodeAddress dst_adr = static_cast<NodeAddress>(data[DESTINATION_ADDRESS_POS]);
  NodeAddress src_adr = static_cast<NodeAddress>(data[SOURCE_ADDRESS_POS]);
  Subnet subnet = static_cast<Subnet>(data[SUBNET_POS]);
  SendMethod send_method = static_cast<SendMethod>(data[SEND_METHOD_POS]);
  uint8_t send_param_1 = data[SEND_PARAMETER_1_POS];
  uint8_t send_param_2 = data[SEND_PARAMETER_2_POS];
  NodeType source_node_type = static_cast<NodeType>(data[SOURCE_NODE_TYPE_POS]);
  MessageType message_type = static_cast<MessageType>(data[MESSAGE_TYPE_POS]);
  uint8_t packet_number = data[PACKET_NUMBER_POS];
  uint8_t payload_len = data[PAYLOAD_LENGTH_POS];
  // Packet data with len=payload_len
  const uint8_t *payload = data + PACKET_HEADER_SIZE;
  const bool primary_furnace_rx = !is_tx && this->primary_mode_ && source_node_type == NodeType::GAS_FURNACE &&
      src_adr == this->primary_furnace_address_ && subnet == GOODMAN_EQUIPMENT_SUBNET &&
      send_method == SendMethod::NO_ROUTE &&
      (dst_adr == GOODMAN_THERMOSTAT_ADDRESS ||
       (dst_adr == GOODMAN_PRIMARY_ADDRESS && this->primary_r2r_rx_window_));
  const bool primary_ack_envelope = primary_furnace_rx && PACKET_IS_DATAFLOW(packet_number) &&
      payload_len == 1 + MAC_ADDRESS_SIZE + SESSION_ID_SIZE &&
      (payload[ACK_POS] == R2R_ACK || payload[ACK_POS] == R2R_NACK);

  // Checksum validation by reading last 2 bytes after the data
  uint16_t crc = (data[PACKET_HEADER_SIZE + payload_len] << 8) | data[PACKET_HEADER_SIZE + payload_len + 1];
  uint16_t crc_check = calculate_crc_(data, PACKET_HEADER_SIZE + payload_len);
  if (crc != crc_check) {
    ESP_LOGW(TAG, "Checksum mismatch. Expected 0x%04X, got 0x%04X", crc, crc_check);
    return;
  }

  // The coordinator may keep an assigned node active through addressed traffic rather than
  // periodic ADDRESS_CONFIRMATION messages. Treat valid coordinator unicast traffic as
  // evidence that this local session is still recognized by the network.
  if (!is_tx && node_id_ != static_cast<NodeAddress>(0) && src_adr == NodeAddress::COORDINATOR &&
      dst_adr == node_id_ && subnet == subnet_) {
    this->last_address_confirm_time_ = now;
  }

  // Notice, the checksum and payload are printed out of order here for viewing convenience!
  ESP_LOGD(TAG,
           "Dir | Dest | Src  | Subnet | Meth | Params | SrcNode | MsgType | PktNum | Len | Checksum | Payload HEX");
  const std::string payload_hex = format_hex_pretty_(payload, payload_len);
  ESP_LOGD(
      TAG,
      "%s  | 0x%02X | 0x%02X | 0x%02X   | 0x%02X | 0x%04X | 0x%02X    | 0x%02X    | 0x%02X   | %-3u | 0x%04X   | %s",
      is_tx ? "TX" : "RX", static_cast<unsigned int>(dst_adr), static_cast<unsigned int>(src_adr),
      static_cast<unsigned int>(subnet), static_cast<unsigned int>(send_method), (send_param_1 << 8) | send_param_2,
      static_cast<unsigned int>(source_node_type),
      static_cast<unsigned int>(message_type), packet_number, payload_len, crc, payload_hex.c_str());
  if (message_type == MessageType::GET_CONFIGURATION ||
      message_type == MessageType::GET_CONFIGURATION_RESPONSE) {
    ESP_LOGI(TAG,
             "GETCFG capture dir=%s src=0x%02X dst=0x%02X subnet=0x%02X method=0x%02X param1=0x%02X "
             "param2=0x%02X node_type=0x%02X msg=0x%02X packet=0x%02X len=%u crc=0x%04X payload=%s",
             is_tx ? "TX" : "RX", static_cast<unsigned int>(src_adr), static_cast<unsigned int>(dst_adr),
             static_cast<unsigned int>(subnet), static_cast<unsigned int>(send_method), send_param_1, send_param_2,
             static_cast<unsigned int>(source_node_type), static_cast<unsigned int>(message_type), packet_number,
              payload_len, crc, payload_hex.c_str());
    if (!is_tx && message_type == MessageType::GET_CONFIGURATION_RESPONSE) {
      if (payload_len < 2) {
          ESP_LOGW(TAG, "GETCFG response too short for record header: len=%u payload=%s", payload_len,
                   payload_hex.c_str());
      } else {
        const uint8_t record_id = payload[0];
        const uint8_t value_len = payload[1];
        const uint16_t actual_value_len = payload_len - 2;
        if (actual_value_len != value_len) {
          ESP_LOGW(TAG, "GETCFG record length mismatch: record_id=0x%02X declared=%u actual=%u", record_id,
                   value_len, static_cast<unsigned int>(actual_value_len));
        } else {
          const std::string value_hex = format_hex_pretty_(payload + 2, value_len);
          ESP_LOGI(TAG, "GETCFG record: record_id=0x%02X value_length=%u value=%s", record_id, value_len,
                   value_hex.c_str());
        }
      }
    }
  }
  if (!is_tx && !primary_ack_envelope && message_type == MessageType::GET_USER_MENU_RESPONSE) {
    if (payload_len < USER_MENU_REQUEST_SIZE) {
      this->last_user_menu_response_valid_ = false;
      const std::string response_hex = format_hex_pretty_(payload, payload_len);
      this->last_user_menu_response_ = "Malformed short response: " + response_hex;
      publish_user_menu_response_();
      ESP_LOGW(TAG, "GET_USER_MENU response too short for six-byte header: len=%u payload=%s", payload_len,
               response_hex.c_str());
    } else {
      const uint16_t fetch_offset = static_cast<uint16_t>(payload[3]) |
                                    (static_cast<uint16_t>(payload[4]) << 8);
      const uint8_t menu_data_len = payload_len - USER_MENU_REQUEST_SIZE;
      this->last_user_menu_file_ = payload[0];
      this->last_user_menu_main_ = payload[1];
      this->last_user_menu_sub_ = payload[2];
      this->last_user_menu_offset_ = fetch_offset;
      this->last_user_menu_data_len_ = menu_data_len;
      this->last_user_menu_response_valid_ = true;
      if (fetch_offset == 0) {
        this->publish_goodman_menu_values_(payload[0], payload[1], payload[2], payload + USER_MENU_REQUEST_SIZE,
                                           menu_data_len);
      }
      if (menu_data_len > 0) {
        const std::string menu_data_hex = format_hex_pretty_(payload + USER_MENU_REQUEST_SIZE, menu_data_len);
        this->last_user_menu_response_ =
            "Menu file " + std::to_string(payload[0]) + " / Main " + std::to_string(payload[1]) + " / Sub " +
            std::to_string(payload[2]) + " / Offset " + std::to_string(fetch_offset) + "\n" +
            format_user_menu_display_(payload + USER_MENU_REQUEST_SIZE, menu_data_len);
        publish_user_menu_response_();
        ESP_LOGI(TAG,
                 "GET_USER_MENU response menu_file=0x%02X main=0x%02X sub=0x%02X offset=0x%04X "
                 "max_return=%u menu_data_len=%u menu_data=%s",
                 payload[0], payload[1], payload[2], fetch_offset, payload[5], menu_data_len,
                 menu_data_hex.c_str());
      } else {
        char response_text[128];
        snprintf(response_text, sizeof(response_text),
                 "menu_file=0x%02X main=0x%02X sub=0x%02X offset=0x%04X max_return=%u data_len=0",
                 payload[0], payload[1], payload[2], fetch_offset, payload[5]);
        this->last_user_menu_response_ = response_text;
        publish_user_menu_response_();
        ESP_LOGI(TAG,
                 "GET_USER_MENU response menu_file=0x%02X main=0x%02X sub=0x%02X offset=0x%04X "
                 "max_return=%u menu_data_len=0",
                 payload[0], payload[1], payload[2], fetch_offset, payload[5]);
      }
    }
  }
  if (is_tx) {
    if (this->direct_poll_command_waiting_tx_) {
      this->direct_poll_command_waiting_tx_ = false;
      this->direct_poll_command_waiting_response_ = true;
      this->direct_poll_command_tx_time_ = now;
    }
    if (message_type == MessageType::TOKEN_OFFER_RESPONSE) {
      // Most likely we won the token offer broadcast
      // We should only respond to 1 token offer per dataflow cycle to give other devices a chance
      has_won_token_broadcast_ = true;
    }
    // Stop here if this is a transmitted message
    return;
  }

  bool is_broadcast = dst_adr == NodeAddress::BROADCAST && (subnet == this->subnet_ || subnet == Subnet::BROADCAST);

  // Signals the start of a new dataflow cycle
  if (message_type == MessageType::NODE_DISCOVERY) {
    has_won_token_broadcast_ = false;
  }

  std::vector<uint8_t> return_payload;
  // Primary mode has its own role-specific incoming-frame handling. The default
  // mode below remains the existing coordinator-assigned client behavior.
  if (this->primary_mode_) {
    this->primary_handle_frame_(payload, payload_len, dst_adr, src_adr, subnet, send_method, send_param_1,
                                source_node_type, message_type, packet_number, now);
  } else if (node_id_ != static_cast<NodeAddress>(0)) {
    /**
     * We are a network member
     */
    if (is_broadcast) {
      /**
       * Message is broadcast to us
       */
      if (message_type == MessageType::ADDRESS_CONFIRMATION) {
        uint8_t idnum = static_cast<uint8_t>(node_id_);
        this->last_address_confirm_time_ = now;
        if (idnum >= payload_len || static_cast<NodeType>(payload[idnum]) != device_type_) {
          ESP_LOGW(TAG, "Not in node list, disconnecting");
          disconnect_();
        }
      } else if (message_type == MessageType::SET_ADDRESS) {
        for (uint8_t i = 0; i < MAC_ADDRESS_SIZE; i++) {
          if (payload[ADDRESS_MAC_POS + i] != this->mac_address_.mac[i]) {
            return;  // Not our MAC
          }
        }
        for (uint8_t i = 0; i < SESSION_ID_SIZE; i++) {
          if (payload[ADDRESS_MAC_POS + MAC_ADDRESS_SIZE + i] != this->session_id_.sessionid[i]) {
            return;  // Not our session ID
          }
        }
        if (payload[ADDRESS_MAC_POS + MAC_ADDRESS_SIZE + SESSION_ID_SIZE] != 0x01) {
          ESP_LOGW(TAG, "Failed to get address!");  // Write byte must be 0x01
          return;
        }
        NodeAddress start_id = this->node_id_;
        this->last_address_confirm_time_ = now;
        this->node_id_ = static_cast<NodeAddress>(payload[ADDRESS_NODE_ID_POS]);
        this->subnet_ = static_cast<Subnet>(payload[ADDRESS_SUBNET_POS]);
        this->last_r2r_time_ = now;
        this->direct_poll_mode_ = false;
        this->direct_poll_command_waiting_tx_ = false;
        this->direct_poll_command_waiting_response_ = false;
        return_payload.push_back(static_cast<uint8_t>(this->node_id_));
        return_payload.push_back(static_cast<uint8_t>(this->subnet_));
        this->mac_address_.write(return_payload);
        this->session_id_.write(return_payload);
        return_payload.push_back(0x01);  // Write byte must be 0x01
        transmit_message_(NodeAddress::COORDINATOR, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0,
                          this->device_type_, PACKET_RESPONSE(message_type),
                          PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload);
        this->awaiting_discovery_ = false;
        ESP_LOGI(TAG, "Network address reassigned: 0x%02X (Old: 0x%02X)", static_cast<unsigned int>(this->node_id_),
                 static_cast<unsigned int>(start_id));
      } else if (message_type == MessageType::TOKEN_OFFER && !has_won_token_broadcast_ &&
                 (pending_messages_.size() > 0 || polling_queue_.size() > 0)) {
        NodeType offer_node_type = static_cast<NodeType>(payload[TOKEN_OFFER_NODE_TYPE_POS]);
        if (offer_node_type == NodeType::ANY || offer_node_type == this->device_type_) {
          return_payload.push_back(static_cast<uint8_t>(this->node_id_));
          return_payload.push_back(static_cast<uint8_t>(this->subnet_));
          this->mac_address_.write(return_payload);
          this->session_id_.write(return_payload);
          transmit_message_(NodeAddress::COORDINATOR, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0,
                            this->device_type_, PACKET_RESPONSE(message_type),
                            PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload, true);
        }
      }
    } else if (dst_adr == this->node_id_ && subnet == this->subnet_) {
      /**
       * Message is addressed to us
       */
      if (message_type == MessageType::SET_NETWORK_NODE_LIST) {
        /**
         * Core network packet
         */
        set_node_list_(payload, payload_len);
        if (this->direct_poll_mode_ && pending_messages_.size() > 0 &&
            !this->direct_poll_command_waiting_tx_ && !this->direct_poll_command_waiting_response_) {
          PendingMessage msg = pending_messages_.front();
          uint16_t command_id = 0;
          if (msg.packet_type == MessageType::SET_CONTROL_COMMAND && msg.payload.size() >= CMD_HEADER_SIZE) {
            command_id = static_cast<uint16_t>(msg.payload[0] | (msg.payload[1] << 8));
          }
          const std::string payload_hex = format_hex_pretty_(msg.payload.data(), msg.payload.size());
          ESP_LOGW(TAG,
                   "Direct-poll fallback: replacing 0x94 node-list response with queued msg=0x%02X command=0x%04X "
                   "method=0x%02X route=0x%02X queue_depth=%u payload=%s",
                   static_cast<unsigned int>(msg.packet_type), command_id, static_cast<unsigned int>(msg.send_method),
                   msg.send_param_1, static_cast<unsigned int>(pending_messages_.size()), payload_hex.c_str());
          return_payload.insert(return_payload.end(), msg.payload.begin(), msg.payload.end());
          this->direct_poll_command_waiting_tx_ = true;
          transmit_message_(src_adr, this->node_id_, this->subnet_, msg.send_method, msg.send_param_1, 0,
                            this->device_type_, msg.packet_type,
                            PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload);
        } else {
          transmit_message_(src_adr, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0, this->device_type_,
                            MessageType::SET_NETWORK_NODE_LIST_RESPONSE,
                            PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1),
                            reinterpret_cast<uint8_t *>(node_list_ + 0), node_list_size_);
        }
      } else if (message_type == MessageType::REQUEST_TO_RECEIVE_RESPONSE) {
        /**
         * R2R section
         */
        this->last_r2r_time_ = now;
        this->direct_poll_mode_ = false;
        this->direct_poll_command_waiting_response_ = false;
        queue_next_poll_(now);
        if (!this->r2r_reply_.empty()) {
          /**
           * We previously received a packet that this R2R is confirming
           */
          ESP_LOGI(TAG, "R2R slot: sending deferred response 0x%02X before pending queue (depth=%u)",
                   r2r_reply_.size() > MESSAGE_TYPE_POS ? r2r_reply_[MESSAGE_TYPE_POS] : 0,
                   static_cast<unsigned int>(pending_messages_.size()));
          tx_message_.clear();
          tx_message_.insert(tx_message_.end(), r2r_reply_.begin(), r2r_reply_.end());
          r2r_reply_.clear();
          message_queued_ = QueuedMessageType::NORMAL;
        } else if (pending_messages_.size() > 0) {
          /**
           * We have packets we need to send, send them!
           */
          PendingMessage msg = pending_messages_.front();
          uint16_t command_id = 0;
          if (msg.packet_type == MessageType::SET_CONTROL_COMMAND && msg.payload.size() >= CMD_HEADER_SIZE) {
            command_id = static_cast<uint16_t>(msg.payload[0] | (msg.payload[1] << 8));
          }
          const std::string payload_hex = format_hex_pretty_(msg.payload.data(), msg.payload.size());
          ESP_LOGI(TAG,
                   "R2R slot: sending queue front msg=0x%02X command=0x%04X method=0x%02X route=0x%02X queue_depth=%u payload=%s",
                   static_cast<unsigned int>(msg.packet_type), command_id, static_cast<unsigned int>(msg.send_method),
                   msg.send_param_1, static_cast<unsigned int>(pending_messages_.size()), payload_hex.c_str());
          return_payload.insert(return_payload.end(), msg.payload.begin(), msg.payload.end());
          transmit_message_(src_adr, this->node_id_, this->subnet_, msg.send_method, msg.send_param_1, 0,
                            this->device_type_, msg.packet_type,
                            PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload);
        } else {
          /**
           * We have nothing to send, just ACK
           */
          return_payload.push_back(R2R_ACK);
          this->mac_address_.write(return_payload);
          this->session_id_.write(return_payload);
          transmit_message_(src_adr, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0, this->device_type_,
                            MessageType::REQUEST_TO_RECEIVE_RESPONSE,
                            PACKET_NUMBER(true, this->subnet_ == Subnet::VERSION_1), return_payload);
        }
      } else {
        /**
         * All other packets addressed to us.
         * We should filter out packets we can't respond to and send NAKs or something instead of always sending an
         * ACK...
         */
        MessageAckAction should_ack = MessageAckAction::UNKNOWN;
        if (pending_messages_.size() > 0) {
          // Check if this is a reply to our request
          if (message_type == pending_messages_.front().packet_type &&
              send_param_1 == pending_messages_.front().send_param_1) {
            should_ack = MessageAckAction::NONE;
            if (payload_len < 1 || payload[ACK_POS] != R2R_ACK) {
              ESP_LOGW(TAG, "Corodinator did not ACK our 0x%02X", static_cast<unsigned int>(message_type));
            }
          } else if (message_type == PACKET_RESPONSE(pending_messages_.front().packet_type) &&
                     send_param_1 == pending_messages_.front().send_param_1) {
            should_ack = MessageAckAction::ACK;
            if (pending_messages_.front().packet_type == MessageType::GET_USER_MENU &&
                message_type == MessageType::GET_USER_MENU_RESPONSE) {
              this->user_menu_request_pending_ = false;
              const auto &request = pending_messages_.front().payload;
              if (request.size() == USER_MENU_REQUEST_SIZE) {
                const uint16_t fetch_offset = static_cast<uint16_t>(request[3]) |
                                              (static_cast<uint16_t>(request[4]) << 8);
                ESP_LOGI(TAG,
                         "Matched GET_USER_MENU response to request menu_file=0x%02X main=0x%02X sub=0x%02X "
                         "offset=0x%04X max_return=%u",
                         request[0], request[1], request[2], fetch_offset, request[5]);
                if (this->goodman_menu_poll_request_pending_) {
                  const auto &expected = GOODMAN_MENU_POLL_SELECTORS[this->goodman_menu_poll_index_];
                  if (request[0] == expected.menu_file && request[1] == expected.main_menu &&
                      request[2] == expected.sub_menu) {
                    this->goodman_menu_poll_request_pending_ = false;
                    this->goodman_menu_poll_index_ = static_cast<uint8_t>(
                        (this->goodman_menu_poll_index_ + 1) % GOODMAN_MENU_POLL_SELECTORS.size());
                    this->goodman_menu_poll_next_time_ = now + GOODMAN_MENU_POLL_INTERVAL;
                  }
                }
              }
            }
            if (poll_request_pending_ && pending_messages_.front().packet_type == pending_poll_message_ &&
                pending_messages_.front().send_method == SendMethod::NODE_TYPE &&
                pending_messages_.front().send_param_1 == static_cast<uint8_t>(pending_poll_node_type_)) {
              poll_request_pending_ = false;
            }
            ESP_LOGI(TAG, "Received response 0x%02X for queued request 0x%02X route=0x%02X; queue_depth=%u",
                     static_cast<unsigned int>(message_type),
                     static_cast<unsigned int>(pending_messages_.front().packet_type), send_param_1,
                     static_cast<unsigned int>(pending_messages_.size()));
            pending_messages_.pop();
            this->direct_poll_command_waiting_response_ = false;
            publish_pending_message_count_();
          }
        }
        if (should_ack == MessageAckAction::UNKNOWN && message_type == MessageType::GET_NODE_ID) {
          should_ack = MessageAckAction::ACK;
          return_payload.push_back(static_cast<uint8_t>(this->device_type_));
          this->mac_address_.write(return_payload);
          this->session_id_.write(return_payload);
          write_message_to_buffer_(r2r_reply_, src_adr, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0,
                                   this->device_type_, PACKET_RESPONSE(message_type),
                                   PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload.data(),
                                   return_payload.size(), false, false);
          ESP_LOGD(TAG, "Deferred response 0x%02X queued for GET_NODE_ID; pending queue depth=%u",
                   static_cast<unsigned int>(PACKET_RESPONSE(message_type)),
                   static_cast<unsigned int>(pending_messages_.size()));
        } else if (should_ack == MessageAckAction::UNKNOWN && message_type == MessageType::GET_NODE_ID_RESPONSE) {
          should_ack = MessageAckAction::ACK;
        } else if (should_ack == MessageAckAction::UNKNOWN &&
                   message_type == MessageType::NETWORK_SHARED_DATA_SECTOR_IMAGE_READ_WRITE_REQUEST) {
          /**
           * For redundant data storage across all network nodes
           */
          NodeType requesting_type = static_cast<NodeType>(payload[0] & 0x7F);  // Clear bit 7 and extract the node type
          std::vector<uint8_t> *shared_data = nullptr;
          auto iter = network_shared_data_.find(requesting_type);
          if (iter == network_shared_data_.end()) {
            shared_data = &network_shared_data_[requesting_type];
          } else {
            shared_data = &iter->second;
          }
          should_ack = MessageAckAction::ACK;
          return_payload.push_back(static_cast<uint8_t>(requesting_type));
          if ((payload[0] & 0x80) == 0) {  // Write operation
            shared_data->clear();
            shared_data->insert(shared_data->end(), payload + 1, payload + payload_len);
          }
          return_payload.insert(return_payload.end(), shared_data->begin(), shared_data->end());
          write_message_to_buffer_(r2r_reply_, src_adr, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0,
                                   this->device_type_, PACKET_RESPONSE(message_type),
                                   PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload.data(),
                                   return_payload.size(), false, false);
        } else if (should_ack == MessageAckAction::UNKNOWN &&
                   message_type == MessageType::NETWORK_SHARED_DATA_SECTOR_IMAGE_READ_WRITE_REQUEST_RESPONSE) {
          should_ack = MessageAckAction::NONE;
          if (payload[ACK_POS] != R2R_ACK) {
            ESP_LOGW(TAG, "Received error during network shared data response!");
          }
        }
        if (should_ack == MessageAckAction::ACK) {
          return_payload.clear();
          return_payload.push_back(R2R_ACK);
          this->mac_address_.write(return_payload);
          this->session_id_.write(return_payload);
          transmit_message_(src_adr, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0, this->device_type_,
                            message_type, PACKET_NUMBER(true, this->subnet_ == Subnet::VERSION_1), return_payload);
        } else if (should_ack == MessageAckAction::NAK) {
          ESP_LOGW(TAG, "We are supposed to NAK to 0x%02X, but don't know how!", static_cast<unsigned int>(message_type));
        } else if (!PACKET_IS_DATAFLOW(packet_number) && should_ack == MessageAckAction::UNKNOWN) {
          ESP_LOGW(TAG, "We are supposed to respond to 0x%02X, but don't know how!",
                   static_cast<unsigned int>(message_type));
        }
      }
    }
  } else {
    /**
     * We are not yet a network member
     */
    if (!awaiting_discovery_ && message_type == MessageType::NODE_DISCOVERY) {
      NodeType discovery_node_type = static_cast<NodeType>(payload[DISCOVERY_NODE_TYPE_POS]);
      if (discovery_node_type == NodeType::ANY || discovery_node_type == this->device_type_) {
        ESP_LOGI(TAG, "Received discovery request, responding...");
        session_id_.setRandom();  // Generate a session ID
        return_payload.push_back(static_cast<uint8_t>(this->device_type_));
        return_payload.push_back(0x00);  // Reserved
        this->mac_address_.write(return_payload);
        this->session_id_.write(return_payload);
        transmit_message_(NodeAddress::COORDINATOR, this->node_id_, Subnet::BROADCAST, SendMethod::NO_ROUTE, 0, 0,
                          this->device_type_, PACKET_RESPONSE(message_type),
                          PACKET_NUMBER(false, this->ct_version_ == 1), return_payload, true);
        awaiting_discovery_ = true;
      }
    } else if (is_broadcast && message_type == MessageType::SET_ADDRESS) {
      for (uint8_t i = 0; i < MAC_ADDRESS_SIZE; i++) {
        if (payload[ADDRESS_MAC_POS + i] != this->mac_address_.mac[i]) {
          return;  // Not our MAC
        }
      }
      for (uint8_t i = 0; i < SESSION_ID_SIZE; i++) {
        if (payload[ADDRESS_MAC_POS + MAC_ADDRESS_SIZE + i] != this->session_id_.sessionid[i]) {
          return;  // Not our session ID
        }
      }
      if (payload[ADDRESS_MAC_POS + MAC_ADDRESS_SIZE + SESSION_ID_SIZE] != 0x01) {
        ESP_LOGW(TAG, "Failed to get address!");  // Write byte must be 0x01
        return;
      }
      NodeAddress start_id = this->node_id_;
      this->last_address_confirm_time_ = now;
      this->node_id_ = static_cast<NodeAddress>(payload[ADDRESS_NODE_ID_POS]);
      this->subnet_ = static_cast<Subnet>(payload[ADDRESS_SUBNET_POS]);
      this->last_r2r_time_ = now;
      this->direct_poll_mode_ = false;
      this->direct_poll_command_waiting_tx_ = false;
      this->direct_poll_command_waiting_response_ = false;
      return_payload.push_back(static_cast<uint8_t>(this->node_id_));
      return_payload.push_back(static_cast<uint8_t>(this->subnet_));
      this->mac_address_.write(return_payload);
      this->session_id_.write(return_payload);
      return_payload.push_back(0x01);  // Write byte must be 0x01
      transmit_message_(NodeAddress::COORDINATOR, this->node_id_, this->subnet_, SendMethod::NO_ROUTE, 0, 0,
                        this->device_type_, PACKET_RESPONSE(message_type),
                        PACKET_NUMBER(false, this->subnet_ == Subnet::VERSION_1), return_payload);
      this->awaiting_discovery_ = false;
      if (start_id == static_cast<NodeAddress>(0)) {
        ESP_LOGI(TAG, "Joined network as address: 0x%02X", static_cast<unsigned int>(this->node_id_));
        call_listener_(DATA_KEY_NETWORK_STATUS,
                       (struct ComfortnetData) {this->device_type_, ComfortnetData::DataType::BOOLEAN, true});
      } else if (start_id != this->node_id_) {
        ESP_LOGI(TAG, "Network address reassigned: 0x%02X (Old: 0x%02X)", static_cast<unsigned int>(this->node_id_),
                 static_cast<unsigned int>(start_id));
      }
    }
  }
  // End network member logic

  // Network eavesdropping logic
  if (PACKET_IS_DATAFLOW(packet_number) && payload_len == 17 && payload[ACK_POS] == R2R_ACK &&
      src_adr != NodeAddress::BROADCAST &&
      static_cast<uint8_t>(src_adr) < MAX_PAYLOAD_SIZE) {  // Simple check for ACK messages
    for (uint8_t i = 0; i < MAC_ADDRESS_SIZE; i++) {
      this->node_mac_list_[static_cast<uint8_t>(src_adr)].mac[i] = payload[i + 1];  // Copy MAC to list
    }
  }
  if (!primary_ack_envelope &&
      (message_type == MessageType::SET_CONTROL_COMMAND || message_type == MessageType::SET_CONTROL_COMMAND_RESPONSE)) {
    if (payload_len < CONTROL_CMD_SIZE) {
      return;
    }
    if (message_type == MessageType::SET_CONTROL_COMMAND_RESPONSE && payload_len <= CONTROL_CMD_SIZE) {
      return;  // This is just an ACK, so we can't get any useful data from it
    }
    CommandType command_type = static_cast<CommandType>((payload[CONTROL_CMD_POS + 1] << 8) | payload[CONTROL_CMD_POS]);
    const uint8_t *cmd_payload = payload + CONTROL_CMD_SIZE;
    uint8_t cmd_payload_len = payload_len - CONTROL_CMD_SIZE;
    ESP_LOGD(TAG, "Command | Payload HEX");
    const std::string cmd_payload_hex = format_hex_pretty_(cmd_payload, cmd_payload_len);
    ESP_LOGD(TAG, "0x%04X  | %s", static_cast<unsigned int>(command_type), cmd_payload_hex.c_str());
    call_command_listener_((struct ComfortnetCommandData) {
        message_type == MessageType::SET_CONTROL_COMMAND ? get_node_type_(dst_adr) : source_node_type,
        get_node_mac_(message_type == MessageType::SET_CONTROL_COMMAND ? dst_adr : src_adr), command_type,
        message_type == MessageType::SET_CONTROL_COMMAND_RESPONSE, cmd_payload, cmd_payload_len});
  } else if ((!PACKET_IS_DATAFLOW(packet_number) || (primary_furnace_rx && !primary_ack_envelope && payload_len > 0)) &&
             (message_type == MessageType::GET_STATUS_RESPONSE ||
                                                    message_type == MessageType::GET_SENSOR_DATA_RESPONSE ||
                                                    message_type == MessageType::GET_CONFIGURATION_RESPONSE ||
                                                    message_type == MessageType::GET_IDENTIFICATION_RESPONSE)) {
    if (source_node_type == NodeType::GAS_FURNACE) {
      log_unknown_furnace_mdi_(message_type, payload, payload_len);
    }
    call_packet_listener_(
        (struct ComfortnetPacketData) {source_node_type, get_node_mac_(src_adr), message_type, payload, payload_len});
  }
  // End network eavesdropping logic
}

void Comfortnet::write_message_to_buffer_(std::vector<uint8_t> &buffer, NodeAddress dst_adr, NodeAddress src_adr,
                                          Subnet subnet, SendMethod send_method, uint8_t send_param_1,
                                          uint8_t send_param_2, NodeType src_node_type, MessageType msg_type,
                                          uint8_t packet_num, const uint8_t *data, uint8_t data_len, bool queue_send,
                                          bool require_arbitration) {
  buffer.clear();
  // Write packet header
  buffer.push_back(static_cast<uint8_t>(dst_adr));
  buffer.push_back(static_cast<uint8_t>(src_adr));
  buffer.push_back(static_cast<uint8_t>(subnet));
  buffer.push_back(static_cast<uint8_t>(send_method));
  buffer.push_back(send_param_1);
  buffer.push_back(send_param_2);
  buffer.push_back(static_cast<uint8_t>(src_node_type));
  buffer.push_back(static_cast<uint8_t>(msg_type));
  buffer.push_back(packet_num);
  buffer.push_back(data_len);
  // Write packet
  if (data_len != 0) {
    buffer.insert(buffer.end(), data, data + data_len);
  }
  // Calculate CRC
  uint16_t crc = calculate_crc_(buffer.data(), PACKET_HEADER_SIZE + data_len);
  buffer.push_back((crc >> 8) & 0xFF);
  buffer.push_back(crc & 0xFF);

  if (queue_send) {
    message_queued_ = require_arbitration ? QueuedMessageType::ARBITRATION : QueuedMessageType::NORMAL;
    if (message_queued_ == QueuedMessageType::ARBITRATION) {
      slot_delay_ = generate_slot_delay_();
      ESP_LOGI(TAG, "Will arbitrate with slot delay of %u", static_cast<unsigned int>(slot_delay_));
    }
  }
}

void Comfortnet::read_buffer_(int bytes_available, uint32_t now) {
  uint8_t bytes[bytes_available];

  if (!this->read_array(bytes, bytes_available)) {
    return;
  }

  for (int i = 0; i < bytes_available; i++) {
    rx_message_.push_back(bytes[i]);

    if (rx_message_.size() > PAYLOAD_LENGTH_POS &&
        rx_message_.size() == PACKET_HEADER_SIZE + rx_message_[PAYLOAD_LENGTH_POS] + PACKET_CRC_SIZE) {
      // We have a full message
      this->handle_message_(false, now);
      rx_message_.clear();
    }
  }
}

void Comfortnet::loop() {
#ifdef ARDUINO
  const uint32_t now = millis();
#else
  const uint32_t now = (uint32_t) (esp_timer_get_time() / 1000);
#endif
  if (this->primary_mode_) {
    this->primary_loop_(now);
  } else {
    if (!polling_due_ && update_interval_millis_ > 0 &&
        now - last_poll_enqueue_time_ >= update_interval_millis_) {
      polling_due_ = true;
    }
    if (node_id_ != static_cast<NodeAddress>(0) && !this->direct_poll_mode_ &&
        (pending_messages_.size() > 0 || (polling_due_ && !polling_queue_.empty())) &&
        now - this->last_r2r_time_ >= R2R_FALLBACK_TIMEOUT) {
      this->direct_poll_mode_ = true;
      ESP_LOGW(TAG, "No R2R for %u ms with %u queued message(s); enabling direct-poll fallback",
               static_cast<unsigned int>(now - this->last_r2r_time_),
               static_cast<unsigned int>(pending_messages_.size()));
    }
    if (this->direct_poll_mode_) {
      queue_next_poll_(now, true);
    }
    if (this->direct_poll_command_waiting_response_ &&
        now - this->direct_poll_command_tx_time_ >= REQUEST_TIMEOUT) {
      this->direct_poll_command_waiting_response_ = false;
      ESP_LOGW(TAG, "Direct-poll fallback command response timed out; command remains queued");
    }
    this->queue_next_goodman_menu_poll_(now);
  }

  if (message_queued_ != QueuedMessageType::NONE) {
    const auto tx_type = static_cast<MessageType>(tx_message_[MESSAGE_TYPE_POS]);
    uint32_t delay = message_queued_ == QueuedMessageType::ARBITRATION ? this->slot_delay_ : MINIMUM_SLOT_DELAY;
    if (now - this->last_read_time_ > delay) {
      if (this->available() > 0 || (this->primary_mode_ && this->primary_conflict_)) {
        // Final check if line is busy
        if (this->primary_mode_ && tx_type == MessageType::NODE_DISCOVERY) {
          this->primary_discovery_queued_ = false;
        } else if (this->primary_mode_ && !this->primary_conflict_ && tx_type == MessageType::SET_ADDRESS) {
          ESP_LOGD(TAG, "Primary 0x7A deferred: bus became busy before UART TX");
          this->primary_tx_queue_.push(this->primary_inflight_);
        }
        message_queued_ = QueuedMessageType::NONE;
        slot_delay_ = 0;
        this->direct_poll_command_waiting_tx_ = false;
        tx_message_.clear();
        if (awaiting_discovery_) {
          session_id_.clear();
        }
        awaiting_discovery_ = false;
      } else {
        if (this->flow_control_pin_ != nullptr) {
          this->flow_control_pin_->digital_write(true);
        }
        this->write_array(tx_message_.data(), tx_message_.size());
        this->flush();
        if (this->flow_control_pin_ != nullptr) {
          this->flow_control_pin_->digital_write(false);
        }
        if (this->primary_mode_ && tx_type == MessageType::NODE_DISCOVERY) {
          this->primary_discovery_queued_ = false;
          this->primary_discovery_sent_ = true;
          this->primary_discovery_tx_at_ = now;
          this->primary_discovery_attempts_++;
          this->primary_state_ = PrimaryControllerState::DISCOVERY_SENT;
          ESP_LOGI(TAG, "Primary UART TX NODE_DISCOVERY (0x79), attempt %u/%u",
                   static_cast<unsigned int>(this->primary_discovery_attempts_),
                   static_cast<unsigned int>(PRIMARY_DISCOVERY_MAX_ATTEMPTS));
        } else if (this->primary_mode_ && tx_type == MessageType::SET_ADDRESS) {
          this->primary_sent_assignment_payload_.assign(tx_message_.begin() + PACKET_HEADER_SIZE,
                                                       tx_message_.end() - PACKET_CRC_SIZE);
          this->primary_address_sent_ = true;
          this->primary_waiting_response_ = true;
          this->primary_last_tx_at_ = now;
          ESP_LOGI(TAG, "Primary UART TX SET_ADDRESS (0x7A) once; waiting %u ms for matching 0xFA",
                   static_cast<unsigned int>(PRIMARY_RESPONSE_TIMEOUT_MS));
        } else if (this->primary_mode_ && tx_type == MessageType::GET_IDENTIFICATION &&
                   this->primary_state_ == PrimaryControllerState::ADVERTISING_UNCONFIRMED) {
          this->primary_rebind_probe_attempts_++;
          this->primary_waiting_response_ = true;
          this->primary_last_tx_at_ = now;
          ESP_LOGI(TAG, "Primary UART TX 0x0E rebind probe %u/%u (%s); waiting for a reply or direct ACK",
                   static_cast<unsigned int>(this->primary_rebind_probe_attempts_),
                   static_cast<unsigned int>(PRIMARY_REBIND_MAX_PROBES),
                   this->primary_inflight_.method == SendMethod::NO_ROUTE ? "direct" : "node-type routed");
        } else if (this->primary_mode_ && tx_type == MessageType::SET_NETWORK_NODE_LIST) {
          this->primary_waiting_response_ = this->primary_inflight_.expects_response;
          this->primary_last_tx_at_ = now;
          if (this->primary_node_list_tx_count_++ == 0) {
            this->primary_first_node_list_tx_at_ = now;
            ESP_LOGI(TAG, "Primary UART TX first SET_NETWORK_NODE_LIST (0x14): furnace assignment %s",
                     this->primary_state_ == PrimaryControllerState::ACTIVE ? "confirmed" : "unconfirmed");
          }
        } else if (this->primary_mode_ && tx_type == MessageType::REQUEST_TO_RECEIVE_RESPONSE) {
          this->primary_r2r_due_ = false;
          this->primary_r2r_rx_window_ = true;
          this->primary_last_r2r_at_ = now;
        }
        this->handle_message_(true, now);
        message_queued_ = QueuedMessageType::NONE;
        slot_delay_ = 0;
        tx_message_.clear();
      }
    }
  }

  // Read Everything that is in the buffer
  int bytes_available = this->available();
  if (bytes_available > 0) {
    this->last_read_time_ = now;
    this->read_buffer_(bytes_available, now);
  } else if (!this->primary_mode_ && node_id_ != static_cast<NodeAddress>(0) &&
             now - this->last_read_time_ > SILENCE_TIMEOUT) {
    ESP_LOGW(TAG, "Network appears to be offline");
    disconnect_();
    // Disconnect
  } else if ((now - this->last_read_time_ > RECEIVE_TIMEOUT) && !rx_message_.empty()) {
    ESP_LOGW(TAG, "Timed out reading partial message");
    rx_message_.clear();
  }
  if (!this->primary_mode_ && node_id_ != static_cast<NodeAddress>(0) &&
      (now - this->last_address_confirm_time_ > NETWORK_TIMEOUT)) {
    ESP_LOGW(TAG, "Dropped from network, discarding session information");
    disconnect_();
  }
}

void Comfortnet::disconnect_() {
  rx_message_.clear();
  tx_message_.clear();
  r2r_reply_.clear();
  message_queued_ = QueuedMessageType::NONE;
  slot_delay_ = 0;
  last_r2r_time_ = 0;
  direct_poll_mode_ = false;
  direct_poll_command_waiting_tx_ = false;
  direct_poll_command_waiting_response_ = false;
  user_menu_request_pending_ = false;
  goodman_menu_poll_request_pending_ = false;
  direct_poll_command_tx_time_ = 0;
  awaiting_discovery_ = false;
  has_won_token_broadcast_ = false;
  polling_due_ = true;
  last_poll_enqueue_time_ = 0;

  node_id_ = static_cast<NodeAddress>(0);
  subnet_ = Subnet::BROADCAST;
  session_id_.clear();
  call_listener_(DATA_KEY_NETWORK_STATUS,
                 (struct ComfortnetData) {this->device_type_, ComfortnetData::DataType::BOOLEAN, false});
}

}  // namespace comfortnet
