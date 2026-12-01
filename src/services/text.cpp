#include "services/text.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "core/value.h"
#include "core/vartable.h"
#include "services/text_raster.h"
#include "sprite/sprite_state.h"
#include "vm/strings.h"

namespace tg {

namespace {

uint16_t word(const uint8_t* p, size_t off) { return uint16_t(p[off] | p[off + 1] << 8); }

// 16-bit arithmetic; the image is never empty, so w-1 and h-1 are >= 0.
int16_t hot(int16_t anchor, int size, bool centre, bool far_side) {
  if (far_side) return int16_t(anchor - size / 2);
  if (centre) return anchor;
  return int16_t(anchor + (size - 1) / 2);
}

}  // namespace

TextObject* TextObjects::create(uint16_t index, const uint8_t* r) {
  auto [it, added] = objects_.try_emplace(index);
  TextObject& t = it->second;
  if (!added) return &t;
  t.index = index;
  t.colour = word(r, 0);
  t.face_handle = word(r, 2);
  t.text_handle = word(r, 4);
  const uint16_t h = word(r, 6);  // a value operand, unlike the raw fields
  t.height = h < kConstantBase ? vars_.get(h) : int16_t(h + kConstantBias);
  t.x = int16_t(word(r, 8));
  t.y = int16_t(word(r, 10));
  t.box_w = word(r, 0x0C);
  t.box_h = word(r, 0x0E);
  t.flags = word(r, 0x10);
  if (strings_.valid(t.face_handle)) t.face = strings_.get(t.face_handle);
  if (strings_.valid(t.text_handle)) t.text = strings_.get(t.text_handle);
  // The original drops the object when this first render fails; here it stays, without pixels.
  render(index);
  return &t;
}

TextObject* TextObjects::get(uint16_t index) {
  auto it = objects_.find(index);
  return it == objects_.end() ? nullptr : &it->second;
}

void TextObjects::destroy(uint16_t index) {
  objects_.erase(index);
  if (focus_ == index) focus_ = 0;
}

void TextObjects::clear() {
  objects_.clear();
  focus_ = 0;
}

bool TextObjects::render(uint16_t index) {
  TextObject* t = get(index);
  if (!t || !raster_) return false;
  // A damaged record must not make the rasterizer allocate a huge image.
  if (t->box_w >= kMaxBitmapDim || t->box_h >= kMaxBitmapDim) return false;
  TextStyle st;
  st.face = t->face;
  st.height = t->height;
  st.colour = uint8_t(t->colour);
  st.flags = t->flags;
  if (t->box_w != 0 && t->box_h != 0) {  // a box needs both sides
    st.box_w = t->box_w;
    st.box_h = t->box_h;
  }
  auto made = raster_->render(t->text, st);
  if (!made) return false;
  const TextImage& im = made.value();
  if (im.w <= 0 || im.h <= 0 || im.w > kMaxBitmapDim || im.h > kMaxBitmapDim ||
      im.px.size() < size_t(im.w) * size_t(im.h))
    return false;

  auto b = std::make_unique<Bitmap>();
  b->hdr.width = uint16_t(im.w);
  b->hdr.height = uint16_t(im.h);
  b->hdr.stride = uint16_t((im.w + 3) & ~3);
  b->hdr.flags = BMP_TOPDOWN;
  b->hdr.own_ref = t->index;  // DIB +0x0E
  b->hdr.hot_x = hot(t->x, im.w, t->flags & 1, t->flags & 2);
  b->hdr.hot_y = hot(t->y, im.h, t->flags & 4, t->flags & 8);
  b->data.assign(size_t(b->hdr.stride) * size_t(im.h), 0);
  for (int y = 0; y < im.h; y++)
    std::memcpy(&b->data[size_t(y) * b->hdr.stride], &im.px[size_t(y) * size_t(im.w)], size_t(im.w));

  std::unique_ptr<Bitmap> old = std::move(t->image);
  t->image = std::move(b);
  if (old) {
    replace_in_users(*t, old.get());
  } else {
    // The first image after failed renders: the users' text cels have no bitmap to match, so
    // they are found by index (empty views of other cels must not match a null `old`).
    const BitmapView now = text_view(*t);
    for (Sprite* s : t->users) {
      bool current = false;
      for (size_t i = 0; i < s->cels.size() && i < s->views.size(); i++)
        if (s->cels[i].is_text && s->cels[i].index == t->index) {
          s->views[i] = now;
          current |= int(i) == s->cur_cel;
        }
      if (current && !(s->parts_valid && !s->parts.empty()) && !s->bitmap_taken)
        s->bounds = compute_bounds(*s);
    }
  }
  return true;  // `old` is freed here, as the original frees the old DIB
}

void TextObjects::set_text(uint16_t index, std::string text) {
  TextObject* t = get(index);
  if (!t) return;
  t->text = std::move(text);
  render(index);
}

void TextObjects::set_colour(uint16_t index, uint16_t colour) {
  TextObject* t = get(index);
  if (!t) return;
  t->colour = colour;
  render(index);
}

void TextObjects::replace_in_users(TextObject& t, const Bitmap* old) {
  const BitmapView now = text_view(t);
  for (Sprite* s : t.users) replace_bitmap(*s, old, now);
}

bool TextObjects::add_user(uint16_t index, Sprite* s) {
  TextObject* t = get(index);
  if (!t) return false;
  remove_user(index, s);
  if (t->users.size() >= kMaxTextUsers) return false;
  t->users.push_back(s);
  return true;
}

void TextObjects::remove_user(uint16_t index, Sprite* s) {
  TextObject* t = get(index);
  if (!t) return;
  t->users.erase(std::remove(t->users.begin(), t->users.end(), s), t->users.end());
}

// The start of an entry, with the render TEXTFOCUS does after it.
bool TextObjects::begin_entry(uint16_t index, const TextEntry& e) {
  TextObject* t = get(index);
  if (!t) return false;
  entry_ = e;
  if (entry_.limit == 0) entry_.limit = kMaxEntryChars;
  backup_ = t->text;
  t->text += kEntryCursor;
  focus_ = index;
  render(index);
  return true;
}

// Enter drops the last character whatever it is (TEXTPRINTF may have replaced
// the text, cursor and all).
EntryEnd TextObjects::end_entry(bool escape) {
  TextObject* t = get(focus_);
  if (!t) {
    focus_ = 0;
    return {};
  }
  if (escape)
    t->text = backup_;
  else if (!t->text.empty())
    t->text.pop_back();
  // The result goes to a string variable unless bit 15 is set; else nothing.
  if (!(entry_.result & 0x8000)) strings_.set(entry_.result, t->text);
  EntryEnd end;
  // 0x8ACF + (Enter ? 1 : 0): the constant operand word of 1 or 0.
  if (entry_.script != 0) end = {entry_.script, uint16_t((escape ? 0 : 1) - kConstantBias)};
  render(focus_);
  focus_ = 0;
  return end;
}

// The DBCS lead-byte path (IsDBCSLeadByte) is never taken with cp1252.
bool TextObjects::entry_insert(uint8_t c) {
  TextObject* t = get(focus_);
  if (!t) return false;
  if (entry_.digits && (c < '0' || c > '9')) return false;
  const int len = int(t->text.size());  // the characters and the cursor
  if (!(len - 1 < int(std::min(entry_.limit, kMaxEntryChars)))) return false;
  t->text.resize(len == 0 ? 0 : size_t(len - 1));  // the cursor's place
  t->text += char(c);
  t->text += kEntryCursor;
  render(focus_);
  return true;
}

// Backspace cuts the text at the character before the last one (the cursor) and
// appends the cursor again; Delete keeps only the cursor.
bool TextObjects::entry_erase(bool all) {
  TextObject* t = get(focus_);
  if (!t) return false;
  if (all) {
    t->text.clear();
  } else {
    if (int(t->text.size()) - 1 < 1) return false;
    t->text.resize(t->text.size() - 2);
  }
  t->text += kEntryCursor;
  render(focus_);
  return true;
}

BitmapView text_view(const TextObject& t) {
  if (!t.image) return BitmapView{};
  return BitmapView{t.image.get(), t.image->hdr.flags, t.image->hdr.hot_x, t.image->hdr.hot_y};
}

}  // namespace tg
