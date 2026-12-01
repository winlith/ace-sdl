#include "services/movie.h"

#include <algorithm>
#include <string>

#include "core/byte_reader.h"
#include "services/audio.h"

namespace tg {

Result<std::vector<MovieCommand>> parse_movie_commands(const uint8_t* p, size_t n) {
  std::vector<MovieCommand> out;
  ByteReader r(p, n);
  size_t pos = 0;
  while (pos < n) {
    MovieCommand c;
    c.offset = pos;
    if (!r.u16(pos, c.op)) return Error{"movie: truncated command at " + std::to_string(pos)};
    switch (c.op) {
      case kMovieFrames:
        c.length = 8;
        break;
      case kMovieDelay:
      case kMovieSync:
        c.length = 4;
        break;
      case kMovieAudio:
        c.length = 2 + kWaveHeaderSize;
        break;
      case kMovieScript:  // unsupported: cut the list here, keep a marker (length 0)
        out.push_back(c);
        return Result<std::vector<MovieCommand>>::ok(std::move(out));
      default:
        return Error{"movie: unknown command " + std::to_string(c.op) + " at " + std::to_string(pos)};
    }
    if (!r.has(pos, c.length)) return Error{"movie: truncated command at " + std::to_string(pos)};
    if (c.op == kMovieFrames) {
      r.u16(pos + 2, c.a);
      r.u16(pos + 6, c.b);
    } else if (c.op == kMovieDelay || c.op == kMovieSync) {
      r.u16(pos + 2, c.a);
    }
    pos += c.length;
    out.push_back(c);
  }
  return Result<std::vector<MovieCommand>>::ok(std::move(out));
}

Result<FrameTable> parse_frame_table(const uint8_t* p, size_t n, size_t stream_size) {
  ByteReader r(p, n);
  FrameTable t;
  if (!r.u16(0, t.loop)) return Error{"movie: frame table has no loop word"};
  const size_t count = (n - 2) / 8;
  t.entries.reserve(count);
  for (size_t i = 0; i < count; i++) {
    const size_t at = 2 + 8 * i;
    MovieEntry e;
    r.u8(at, e.kind);
    r.u8(at + 1, e.state);
    r.u16(at + 2, e.size);
    r.u32(at + 4, e.offset);
    if (e.kind > kEntryAudio) e.kind = kEntryDelta;
    if (size_t(e.offset) > stream_size || size_t(e.size) > stream_size - size_t(e.offset))
      return Error{"movie: entry " + std::to_string(i) + " lies outside the stream"};
    t.entries.push_back(e);
  }
  return Result<FrameTable>::ok(std::move(t));
}

namespace {

// SPRITEDIBGETBOX: left = (1 - w) / 2 + hot_x, top = hot_y - (h - 1) / 2 (C truncating division).
struct Box {
  int left, top, right, bottom;
};
Box box_of(int w, int h, int hx, int hy) {
  const int left = (1 - w) / 2 + hx;
  const int top = hy - (h - 1) / 2;
  return {left, top, left + w, top + h};
}

Bitmap topdown_bitmap(const BitmapHeader& src, const std::vector<uint8_t>& px) {
  Bitmap b;
  b.hdr.width = src.width;
  b.hdr.height = src.height;
  b.hdr.stride = uint16_t((src.width + 3) & ~3);
  b.hdr.flags = BMP_TOPDOWN;
  b.hdr.hot_x = src.hot_x;
  b.hdr.hot_y = src.hot_y;
  b.data.assign(size_t(b.hdr.stride) * b.hdr.height, 0);
  for (size_t y = 0; y < src.height; y++)
    std::copy(px.begin() + y * src.width, px.begin() + (y + 1) * src.width, b.data.begin() + y * b.hdr.stride);
  return b;
}

}  // namespace

MovieCanvas::MovieCanvas() {
  BitmapHeader h;
  h.width = h.height = 1;
  bmp_ = topdown_bitmap(h, std::vector<uint8_t>{0});
}

Status MovieCanvas::apply(const uint8_t* frame, size_t n) {
  auto parsed = parse_bitmap(frame, n);
  if (!parsed) return parsed.error();
  const Bitmap& nb = parsed.value();
  std::vector<uint8_t> px = bitmap_pixels_topdown(nb);
  const int w = nb.hdr.width, h = nb.hdr.height;

  if (nb.hdr.flags & 0x02) {  // merge: non-zero pixels onto the canvas, in place
    const int cw = bmp_.hdr.width, ch = bmp_.hdr.height;
    const int mw = std::min(w, cw), mh = std::min(h, ch);
    for (int y = 0; y < mh; y++)
      for (int x = 0; x < mw; x++) {
        const uint8_t v = px[size_t(y) * w + x];
        if (v) bmp_.data[size_t(y) * bmp_.hdr.stride + x] = v;
      }
    bmp_.version = new_bitmap_version();
    return Status::success();
  }
  if (nb.hdr.flags & 0x01) {  // fill 0xFF holes from the old canvas over the box intersection
    const Box ob = box_of(bmp_.hdr.width, bmp_.hdr.height, bmp_.hdr.hot_x, bmp_.hdr.hot_y);
    const Box nbx = box_of(w, h, nb.hdr.hot_x, nb.hdr.hot_y);
    const int x0 = std::max(ob.left, nbx.left), y0 = std::max(ob.top, nbx.top);
    const int x1 = std::min(ob.right, nbx.right), y1 = std::min(ob.bottom, nbx.bottom);
    for (int y = y0; y < y1; y++)
      for (int x = x0; x < x1; x++) {
        uint8_t& d = px[size_t(y - nbx.top) * w + (x - nbx.left)];
        if (d == 0xFF) d = bmp_.data[size_t(y - ob.top) * bmp_.hdr.stride + (x - ob.left)];
      }
  }
  bmp_ = topdown_bitmap(nb.hdr, px);
  return Status::success();
}

std::vector<uint8_t> join_audio(const FrameTable& t, const uint8_t* stream, size_t n) {
  std::vector<uint8_t> out;
  for (const MovieEntry& e : t.entries) {
    if (e.kind != kEntryAudio) continue;
    if (size_t(e.offset) > n || size_t(e.size) > n - size_t(e.offset)) continue;
    out.insert(out.end(), stream + e.offset, stream + e.offset + e.size);
  }
  return out;
}

// ---- the player ----

namespace {
// Late = at least 500 ms behind (32-bit due, no wrap handling like the original's
// comparisons: 49.7 days of uptime).
constexpr uint64_t kLateMs = 500;
constexpr int kSkipBatch = 10;
}  // namespace

Result<std::unique_ptr<Movie>> Movie::create(uint16_t res, Span<const uint8_t> commands,
                                             std::vector<uint8_t> stream, Span<const uint8_t> table,
                                             IAudio* audio) {
  auto cmds = parse_movie_commands(commands.data(), commands.size());
  if (!cmds) return cmds.error();
  auto tab = parse_frame_table(table.data(), table.size(), stream.size());
  if (!tab) return tab.error();
  std::unique_ptr<Movie> m(new Movie());
  m->res_ = res;
  m->audio_ = audio;
  m->cmd_bytes_.assign(commands.data(), commands.data() + commands.size());
  m->stream_ = std::move(stream);
  m->cmds_ = cmds.take();
  m->table_ = tab.take();
  m->audio_data_ = join_audio(m->table_, m->stream_.data(), m->stream_.size());
  return Result<std::unique_ptr<Movie>>::ok(std::move(m));
}

Movie::~Movie() {
  if (audio_ && audio_started_) audio_->stop_wave(res_, last_now_);  // AUDIODESTROYWAVE
  if (audio_ && audio_known_) audio_->release(res_);
}

// A frame run starts counting its entries when it becomes current.
void Movie::prime() {
  if (cmd_ < cmds_.size() && cmds_[cmd_].op == kMovieFrames) remaining_ = cmds_[cmd_].a;
}

void Movie::consume() {
  cmd_++;
  prime();
}

bool Movie::claim(const void* sprite) {
  if (owner_ && owner_ != sprite) return false;
  owner_ = sprite;
  if (started_) restart(last_now_);
  started_ = true;
  fresh_ = true;
  finished_ = false;
  prime();
  return true;
}

// From the beginning; the entries' skip marks are cleared. The old sound is cut
// (the original keeps it playing next to the new one; the port has one wave per resource).
void Movie::restart(uint32_t now) {
  if (audio_ && audio_started_) audio_->stop_wave(res_, now);
  audio_started_ = false;
  cmd_ = 0;
  entry_ = 0;
  for (MovieEntry& e : table_.entries) e.state = 0;
  scan_done_ = false;
  key_only_ = false;
  late_ = false;
}

void Movie::pause(bool on, uint32_t now) {
  if (on) {
    paused_at_ = now;
    paused_ = true;
  } else if (paused_) {
    due_ += now - paused_at_;
    paused_ = false;
  }
}

// The next ten delta frames not read yet are marked skipped. The original
// scans from its read-ahead cursor, a streaming detail ahead of the frame being played; the port
// starts at the next entry to play. Once the scan has met the end of the table it does not repeat.
void Movie::mark_skipped() {
  size_t i = entry_;
  int left = kSkipBatch;
  for (; i < table_.entries.size() && left > 0; i++) {
    MovieEntry& e = table_.entries[i];
    if (e.state == 0 && e.kind == kEntryDelta) {
      e.state = 1;
      left--;
    }
  }
  if (i >= table_.entries.size()) scan_done_ = true;
}

// A frame run: one table entry per step.
bool Movie::frame_step(const MovieCommand& c) {
  if (entry_ >= table_.entries.size()) {
    note("frame table ends before the frame run does");
    return false;
  }
  const MovieEntry& e = table_.entries[entry_];
  if (e.kind == kEntryAudio) {  // consumed on its own: no delay, the run does not count it
    entry_++;
    return true;
  }
  if (e.state == 0 && !late_ && (!key_only_ || e.kind == kEntryKey)) {
    Status st = canvas_.apply(stream_.data() + e.offset, e.size);
    if (!st) {
      note("frame " + std::to_string(entry_) + ": " + st.error().message);
      return false;
    }
    composed_ = true;
    key_only_ = false;
  }
  delay_ = c.b;
  entry_++;
  if (--remaining_ == 0) consume();
  return true;
}

// Cmd 3 starts the sound; the data is the 28-byte header and the joined chunks, a
// type-9 resource. A header that does not parse, or no sound device, plays silently.
void Movie::start_audio(const MovieCommand& c, uint32_t now) {
  if (!audio_) return;
  const uint8_t* hdr = cmd_bytes_.data() + c.offset + 2;
  auto info = parse_wave_header(hdr, kWaveHeaderSize);
  if (!info) {
    note("sound: " + info.error().message);
    return;
  }
  std::vector<uint8_t> whole(hdr, hdr + kWaveHeaderSize);
  whole.insert(whole.end(), audio_data_.begin(), audio_data_.end());
  audio_known_ = true;
  audio_started_ = true;
  audio_->play_wave(res_, info.value(), PlayParams{}, now, Span<const uint8_t>(whole));
}

bool Movie::step(uint32_t now) {
  const MovieCommand c = cmds_[cmd_];
  delay_ = 0;
  switch (c.op) {
    case kMovieFrames:
      return frame_step(c);
    case kMovieDelay:
      delay_ = c.a;
      break;
    case kMovieAudio:
      start_audio(c, now);
      sync_ = 1;
      due_ = now;
      break;
    case kMovieSync:
      sync_ = c.a;
      due_ = now;
      break;
    default:  // the marker of an unsupported script command (cmd 5)
      note("unsupported script command in the movie's command list; the movie ends here");
      return false;
  }
  consume();
  return true;
}

void Movie::finish(uint32_t now) {
  if (audio_ && audio_started_) audio_->stop_wave(res_, now);
  audio_started_ = false;
  finished_ = true;
}

// The player's call, after the claim.
Movie::Step Movie::call(uint32_t now) {
  Step out;
  last_now_ = now;
  if (!started_ || finished_) return out;
  if (fresh_) {  // the clock starts with the claim
    due_ = now;
    fresh_ = false;
    if (table_.loop != 0) note("frame table loops: not supported, plays once");
  }
  out.playing = true;
  if (now < due_) return out;
  composed_ = false;
  late_ = sync_ != 0 && uint64_t(now) >= uint64_t(due_) + kLateMs;
  if (late_) {
    if (!scan_done_) mark_skipped();
    key_only_ = true;
  }
  do {
    if (cmd_ >= cmds_.size() || !step(now)) {
      finish(now);
      return Step{};
    }
    if (composed_) out.frame_ready = true;
    if (sync_ == 0) due_ = now;
    due_ += delay_;
  } while (due_ < now && late_);  // strict, as the original's loop condition
  return out;
}

}  // namespace tg
