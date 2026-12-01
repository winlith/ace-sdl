// Type-11 movies: command list, frame table, frame composition, audio.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/result.h"
#include "core/span.h"
#include "res/bitmap.h"

namespace tg {

class IAudio;

// One record of the type-11 command list (u16 words). `offset` / `length` locate the whole record
// (op word included) inside the resource.
//   1 frame run   a = count, b = delay ms          (length 8; the third word is runtime state)
//   2 delay       a = delay ms                      (length 4)
//   3 start audio the 28-byte type-9 wave header follows the op word (length 30)
//   4 sync mode   a = syncMode                      (length 4)
//   5 script cmd  unsupported: its size depends on a script opcode at +2, so the
//                 parser stops here. The list ends with a marker {op 5, length 0, offset = where
//                 the cmd 5 starts}; nothing after it is read. The player traces it and finishes
//                 the movie when it reaches the marker.
enum : uint16_t { kMovieFrames = 1, kMovieDelay = 2, kMovieAudio = 3, kMovieSync = 4, kMovieScript = 5 };
struct MovieCommand {
  uint16_t op = 0;
  uint16_t a = 0, b = 0;
  size_t offset = 0;
  size_t length = 0;
};
Result<std::vector<MovieCommand>> parse_movie_commands(const uint8_t* p, size_t n);

enum : uint8_t { kEntryKey = 0, kEntryDelta = 1, kEntryAudio = 2 };
struct MovieEntry {
  // 0 key frame, 1 delta (droppable) frame, 2 audio chunk. Any other value in the file is a
  // bitmap that is not a key frame, so it is read as 1.
  uint8_t kind = 0;
  // The table's state byte: 0 in the files. Non-zero = skipped; the original decodes a frame only
  // while it is 0, so the player must consume a non-zero entry without decoding it.
  uint8_t state = 0;
  uint16_t size = 0;
  uint32_t offset = 0;  // into the stream resource
};
struct FrameTable {
  uint16_t loop = 0;  // nonzero: the original restarts at entry 0 (the caller traces it)
  std::vector<MovieEntry> entries;
};
// `stream_size` is the size of the stream resource every entry must lie inside. A tail that is not
// a whole 8-byte entry is ignored.
Result<FrameTable> parse_frame_table(const uint8_t* p, size_t n, size_t stream_size);

// The movie's current frame. Starts as a 1x1 bitmap of index 0. bitmap() is a raw top-down
// bitmap (BMP_TOPDOWN, stride = (w+3)&~3) with the current hot spot.
class MovieCanvas {
 public:
  MovieCanvas();
  const Bitmap& bitmap() const { return bmp_; }
  // Decodes one frame (a whole type-1 bitmap) and composes it: header flag 0x02 merges its
  // non-zero pixels in place (the canvas keeps size and hot spot); flag 0x01 first fills the new
  // frame's 0xFF pixels from the old canvas over the box intersection, then replaces; otherwise
  // replaces. On error the canvas is unchanged.
  Status apply(const uint8_t* frame, size_t n);

 private:
  Bitmap bmp_;
};

// The kind-2 chunks in table order. Entries outside the stream are skipped.
std::vector<uint8_t> join_audio(const FrameTable& t, const uint8_t* stream, size_t n);

// The player. One object per loaded type-11 resource; it
// owns copies of the three resources. `audio` may be null (video without sound); the sound goes
// through IAudio::play_wave / stop_wave under the movie's resource index `res`.
class Movie {
 public:
  // A movie whose command list or frame table does not parse is an error. The stream (3.5 MB for
  // the intro) is taken by value so a caller can move it in.
  static Result<std::unique_ptr<Movie>> create(uint16_t res, Span<const uint8_t> commands,
                                               std::vector<uint8_t> stream, Span<const uint8_t> table,
                                               IAudio* audio);
  ~Movie();  // stops its sound
  Movie(const Movie&) = delete;
  Movie& operator=(const Movie&) = delete;

  // `playing` false = done (the end, a failure, or never claimed): the op-23 record completes.
  // `frame_ready`: frame() holds a new frame to show.
  struct Step {
    bool playing = false;
    bool frame_ready = false;
  };
  // The proc body: call it with every op-23 dispatch of the claiming sprite.
  Step call(uint32_t now);
  const Bitmap& frame() const { return canvas_.bitmap(); }

  // False: another sprite holds the movie. A movie that was started before restarts
  // from the beginning; its clock starts with the next call().
  bool claim(const void* sprite);
  // The owner is gone (its sprite was unloaded).
  void release_claim() { owner_ = nullptr; }
  bool owned_by(const void* sprite) const { return owner_ == sprite; }
  // Pausing remembers `now`, resuming shifts the due time by the time paused.
  void pause(bool on, uint32_t now);

  bool finished() const { return finished_; }
  size_t entry() const { return entry_; }  // the next table entry to be consumed
  // Notes (loop flag, an unsupported script command, a failed frame) go here.
  void set_trace(std::function<void(const std::string&)> t) { trace_ = std::move(t); }

 private:
  Movie() = default;
  void prime();                           // readies the current command
  bool step(uint32_t now);                // one command; false = failed
  bool frame_step(const MovieCommand& c);
  void consume();                         // the current command is done
  void mark_skipped();
  void start_audio(const MovieCommand& c, uint32_t now);
  void finish(uint32_t now);
  void restart(uint32_t now);
  void note(const std::string& s) const {
    if (trace_) trace_(s);
  }

  uint16_t res_ = 0;
  IAudio* audio_ = nullptr;
  std::vector<uint8_t> cmd_bytes_, stream_, audio_data_;
  std::vector<MovieCommand> cmds_;
  FrameTable table_;
  MovieCanvas canvas_;
  std::function<void(const std::string&)> trace_;

  const void* owner_ = nullptr;
  bool started_ = false, fresh_ = false, finished_ = false;
  size_t cmd_ = 0, entry_ = 0;
  uint16_t remaining_ = 0;
  uint32_t due_ = 0, delay_ = 0, last_now_ = 0, paused_at_ = 0;
  uint16_t sync_ = 0;
  bool late_ = false, key_only_ = false, scan_done_ = false, composed_ = false, paused_ = false;
  bool audio_started_ = false, audio_known_ = false;
};

}  // namespace tg
