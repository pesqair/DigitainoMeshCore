#pragma once

#include <Mesh.h>
#include "Conversations.h"

#define MSG_LOG_SIZE 16
static_assert(MSG_LOG_SIZE <= CONV_MAX, "Conversations.h can't hold the whole log");

struct MessageLogEntry : ConvEntry {
  char origin[24];
  char text[164];
  bool is_sent;
  bool resent;          // from this device, with "Resend"
  uint8_t path_len;     // hops: 0=direct/self, 0xFF=DM, else=flood hops
  uint8_t path_hash_size;   // 1, 2, or 3 bytes per hop hash in path[]
  uint8_t path[MAX_PATH_SIZE]; // repeater hashes (hop_i at offset i*path_hash_size, hash_size bytes each)
  int16_t rssi;             // RSSI at receive time (0 = not recorded)
  int8_t  snr_x4;           // SNR * 4 at receive time (0.25 dB resolution)
  // Sent message repeat tracking
  uint8_t packet_hash[MAX_HASH_SIZE]; // for matching RX packets against sent messages
  uint8_t heard_repeats;    // count of heard retransmissions
  int16_t repeat_rssi;      // RSSI of most recent repeat heard
  int8_t  repeat_snr_x4;    // SNR*4 of most recent repeat heard
  uint8_t repeat_path[MAX_PATH_SIZE]; // unique repeater hashes (entry_i at offset i*repeat_path_hash_size)
  uint8_t repeat_path_hash_size; // 1, 2, or 3 bytes per entry in repeat_path[]
  int16_t repeat_path_rssi[MAX_PATH_SIZE]; // per-repeater RSSI
  int8_t  repeat_path_snr_x4[MAX_PATH_SIZE]; // per-repeater SNR*4
  uint8_t repeat_path_len;  // count of unique repeaters heard
  uint8_t tx_count;         // number of times this message was transmitted
  uint32_t expected_ack;    // ACK hash for delivery tracking (DMs only)
  uint32_t older_acks[3];   // of earlier transmissions of this message: they count as well
  bool delivered;           // true when delivery ACK received

  bool isChannel() const { return conv.channel_idx >= 0; }
  // After sending it again
  void addExpectedAck(uint32_t ack) {
    if (ack == expected_ack) return;
    older_acks[2] = older_acks[1];
    older_acks[1] = older_acks[0];
    older_acks[0] = expected_ack;
    expected_ack = ack;
  }
  bool isAckedBy(uint32_t ack) const {
    return ack != 0 && (ack == expected_ack || ack == older_acks[0] || ack == older_acks[1] || ack == older_acks[2]);
  }
  bool canResend() const { return is_sent && !delivered && heard_repeats == 0; }
};
