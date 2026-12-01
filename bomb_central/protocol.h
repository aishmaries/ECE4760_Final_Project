// protocol.h
// The message format shared by the central Pico and every module.
// Copy this exact file into each module's project.

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define GAME_PORT 4210

// What kind of message this is
typedef enum {
    MSG_HELLO  = 1,   // module -> central: "I just joined"
    MSG_STATUS = 2,   // module -> central: heartbeat + current state
    MSG_ACK    = 3,   // central -> module: "got your message"
    MSG_START  = 4,   // central -> module: round begins (value = seed)
    MSG_TICK   = 5,   // central -> module: value = time left in ms
    MSG_END    = 6    // central -> module: round over
} msg_type_t;

// Which puzzle a module is
typedef enum {
    MOD_WIRES     = 1,
    MOD_KEYPAD    = 2,
    MOD_FREQUENCY = 3,
    MOD_MORSE     = 4,
    MOD_CPU_PANEL = 5,
    MOD_DIAL      = 6
} module_type_t;

// A module's current state
typedef enum {
    STATE_WAITING = 0,
    STATE_ACTIVE  = 1,
    STATE_SOLVED  = 2,
    STATE_STRIKE  = 3
} module_state_t;

// Every message is exactly this 8-byte struct.
// "packed" stops the compiler from adding hidden padding bytes,
// so the sender and receiver see the same layout.
typedef struct __attribute__((packed)) {
    uint8_t  type;          // msg_type_t
    uint8_t  module_type;   // module_type_t (0 when the central sends)
    uint8_t  seq;           // sequence number, matched up with ACKs
    uint8_t  state;         // module_state_t (in an ACK: the module's slot)
    uint32_t value;         // seed, time left, etc. (in an ACK: modules connected)
} packet_t;

#endif