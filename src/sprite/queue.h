// Sprite animation queues: type-16 records run per tick.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/span.h"
#include "sprite/world.h"

namespace tg {

struct Point {
  int x = 0, y = 0;
};

// Byte size of the record at p, or 0 if the
// op is unknown or the record does not fit in `avail` bytes.
size_t record_size(const uint8_t* p, size_t avail);

// Operand decode: no var table -> raw; v < 0x159F -> vars.get(v); else
// the constant int16(v + 0x7531).
int16_t decode_value(const World& w, uint16_t v);

// SPRITESETQUEUE: copies the queue and starts its first record. A null or empty queue is
// ignored.
void set_queue(World& w, Sprite& s, const uint8_t* data, size_t n, uint32_t now);
// SPRITEEMPTYQUEUE: drops the queue, zeroes both timers and periods, sets live (bit only),
// clears break_loops, pending_advance and fixed_rate.
void empty_queue(Sprite& s);
// Moves to the next record (following loops) and initialises it. Returns
// false when the queue ended (it is then emptied).
bool advance(World& w, Sprite& s, uint32_t now);
// Runs the current record; true when it is complete.
bool dispatch(World& w, Sprite& s, uint32_t now);

// Does nothing without a background bitmap or for a hidden sprite. Otherwise stamps
// the sprite (World::on_comp_to_background) and, unless `keep`, hides it and empties its queue.
void comp_to_background(World& w, Sprite& s, bool keep);

// SPRITEPOSTMESSAGE / SPRITESENDMESSAGE: op_and_args = {op, args...} with
// raw (unencoded) argument values.
void post_message(World& w, Sprite& s, Span<const int16_t> op_and_args, uint32_t now);
void send_message(World& w, Sprite& s, Span<const int16_t> op_and_args, uint32_t now);

// p0 + round-half-away((target - p0) * step / n), 16-bit maths.
Point line_step(Point p0, Point target, uint16_t step, uint16_t n);
// Quadratic through `mid` at t = 1/2, t in 1/1024 units, 64-bit products.
Point curve_step(Point p0, Point mid, Point end, uint16_t step, uint16_t n);

}  // namespace tg
