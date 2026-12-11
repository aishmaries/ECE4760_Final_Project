// protocol.h
// The message format shared by the central Pico and every module.
// Copy this exact file into each module's project.
//
// Every Pico joins the same Wi-Fi network (see wifi_config.h).
// The central listens for UDP on GAME_PORT. A module doesn't know the
// central's address at first, so it broadcasts until the central replies,
// then sends straight to the address the reply came from.
//
// The conversation is one simple loop, about 10 times a second:
//
//   module  -> central : MSG_STATUS
//                          state = module_state_t (waiting / active / solved)
//                          value = STATUS_VALUE(round, strikes)
//   central -> module  : MSG_ACK
//                          state = game_phase_t (idle / running / won / lost)
//                          value = ACK_VALUE(round, progress)
//   module  -> central : MSG_START (fuse module's limit switch)
//                          "start the game now"; answered with a normal ACK
//
// What each side tells the other:
//   Central -> modules (the game phase in every ACK):
//     PHASE_RUNNING  the game has begun (new round number = new puzzle)
//     PHASE_WON      the game was completed successfully
//     PHASE_LOST     the game wasn't solved (3 strikes or time ran out)
//   Modules -> central (in every STATUS):
//     strikes        this module's strike total for the round; when it goes
//                    up, the central counts a strike
//     bird           (bird button module) which bird song the central should play
//                    right now, 0 = none. Sent in every STATUS while it's needed.
//     STATE_SOLVED   this module is solved; when every connected module is
//                    solved, the central declares the game won
//                    (the fuse module is never "solved" and doesn't count)
//     MSG_START      the fuse module asks the central to start the game
//
// Because every packet carries the full current state (not "a strike just
// happened"), a lost packet is fixed by the next one, and a repeated packet
// can't count a strike twice. The central counts a module's strikes by
// watching its strike total go up during the current round.

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define GAME_PORT 4210

// Length of one game in seconds (the central's countdown): 600 = 10 minutes.
// To change it: edit this number, then copy this protocol.h into every module
// folder and rebuild the central AND the bird button module (it uses it to
// time the bird). Max 5999 (99:59 on the display).
#define GAME_SECONDS 600

// What kind of message this is
typedef enum {
    MSG_HELLO  = 1,   // module -> central: "I just joined" (optional, handled like STATUS)
    MSG_STATUS = 2,   // module -> central: heartbeat + current state
    MSG_ACK    = 3,   // central -> module: reply to every HELLO/STATUS, carries the game phase
    MSG_START  = 4,   // module -> central: start the game (fuse module's limit switch)
    MSG_TICK   = 5,   // (not used yet)
    MSG_END    = 6    // (not used yet)
} msg_type_t;

// Which puzzle a module is
typedef enum {
    MOD_WIRES     = 1,
    MOD_KEYPAD    = 2,
    MOD_FREQUENCY = 3,
    MOD_MORSE     = 4,
    MOD_CPU_PANEL = 5,
    MOD_DIAL      = 6,
    MOD_FUSE      = 7,   // limit switch starts the game, servo burns the fuse
    MOD_BIRD      = 8,   // needy module: a bird sings, press its colour button
    MOD_RFID      = 9    // put each RFID tag on its own reader
} module_type_t;

// Bird songs the central can play (bird button module). The number also picks
// the button: 1 red = cardinal, 2 yellow = goldfinch, 3 blue = blue jay,
// 4 brown = Montezuma oropendola.
typedef enum {
    BIRD_NONE      = 0,
    BIRD_CARDINAL  = 1,
    BIRD_GOLDFINCH = 2,
    BIRD_BLUE_JAY  = 3,
    BIRD_MONTEZUMA = 4
} bird_t;

// A module's current state (in MSG_STATUS)
typedef enum {
    STATE_WAITING = 0,   // no round running: module ignores the player
    STATE_ACTIVE  = 1,   // round running, puzzle not solved yet
    STATE_SOLVED  = 2,   // round running, puzzle solved
    STATE_STRIKE  = 3    // (not used: strikes are counted in value instead)
} module_state_t;

// The game phase, decided by the central (in MSG_ACK)
typedef enum {
    PHASE_IDLE    = 0,   // waiting for the start button: modules do nothing
    PHASE_RUNNING = 1,   // the game has begun: countdown running, modules play
    PHASE_LOST    = 2,   // not solved: 3 strikes (exploded) or time ran out
    PHASE_WON     = 3    // completed: every module solved (or the win button)
} game_phase_t;

// MSG_STATUS value: round number in the top 16 bits, then the bird to play
// (bird_t, 8 bits), then strikes (bottom 8 bits).
// The round number lets the central ignore strikes from an older round.
#define STATUS_VALUE(round, strikes)  STATUS_VALUE_BIRD(round, BIRD_NONE, strikes)
#define STATUS_VALUE_BIRD(round, bird, strikes) \
    (((uint32_t)(round) << 16) | (((uint32_t)(bird) & 0xFFu) << 8) | ((uint32_t)(strikes) & 0xFFu))
#define STATUS_ROUND(value)           ((uint16_t)((value) >> 16))
#define STATUS_BIRD(value)            ((uint8_t)(((value) >> 8) & 0xFFu))
#define STATUS_STRIKES(value)         ((uint16_t)((value) & 0xFFu))

// MSG_ACK value: round number in the bottom 16 bits, game progress in the top 16.
// progress = how much of the countdown has passed: 0 = just started,
// 65535 = time's up. It freezes when the game is won or lost.
// (Older module code that reads (uint16_t)value still gets the round number.)
#define ACK_VALUE(round, progress)    (((uint32_t)(progress) << 16) | ((round) & 0xFFFFu))
#define ACK_ROUND(value)              ((uint16_t)((value) & 0xFFFFu))
#define ACK_PROGRESS(value)           ((uint16_t)((value) >> 16))
#define PROGRESS_MAX                  65535u

// Every message is exactly this 8-byte struct.
// "packed" stops the compiler from adding hidden padding bytes,
// so the sender and receiver see the same layout.
typedef struct __attribute__((packed)) {
    uint8_t  type;          // msg_type_t
    uint8_t  module_type;   // module_type_t (0 when the central sends)
    uint8_t  seq;           // sequence number, copied into the ACK
    uint8_t  state;         // STATUS: module_state_t   ACK: game_phase_t
    uint32_t value;         // STATUS: STATUS_VALUE()   ACK: round number
} packet_t;

#endif
