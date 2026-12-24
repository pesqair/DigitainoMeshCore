#pragma once

#include <Packet.h>

// True if the hashes in the path of a received packet end with the node whose transmission we
// heard. Only a flood does that: each repeater appends itself. On a direct route the path holds
// the hops that are still ahead, each one takes itself off before it sends. And a trace, which
// is always on a direct route, collects SNR values there instead of hashes.
static inline bool pathEndsWithTransmitter(uint8_t route_type, uint8_t payload_type) {
  return (route_type == ROUTE_TYPE_FLOOD || route_type == ROUTE_TYPE_TRANSPORT_FLOOD) && payload_type != PAYLOAD_TYPE_TRACE;
}
