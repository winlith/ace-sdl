// Text objects behind type-19 resources: the
// state scripts change and the rendered 8-bit bitmap the user sprites draw as a cel.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "res/bitmap.h"

namespace tg {

class ITextRasterizer;
class SceneStrings;
class VarTable;
struct Sprite;

constexpr size_t kTextRecordSize = 20;
constexpr char kEntryCursor = '_';         // appended to the text being edited
constexpr uint8_t kMaxEntryChars = 127;     // the default length limit
constexpr size_t kMaxTextUsers = 8;  // the object's user slot list

struct TextObject {
  uint16_t index = 0;  // own resource index (obj+0), also the bitmap's own_ref (DIB +0x0E)
  uint16_t colour = 0, face_handle = 0, text_handle = 0;
  int16_t height = 0;  // decoded once, when the font is made
  int16_t x = 0, y = 0;
  uint16_t box_w = 0, box_h = 0;
  uint16_t flags = 0;
  std::string face;  // the face name as read at creation (the font cache key)
  std::string text;
  std::vector<Sprite*> users;  // sprites with this object as a cel, at most kMaxTextUsers
  // The rendered text: top-down, stride (w+3)&~3, with its hot spot. Null without a
  // rasterizer (or while every render has failed).
  std::unique_ptr<Bitmap> image;
};

// TEXTFOCUS (0x36) operands +4..+10, which the original keeps with the opcode and the object
// word in the text object.
struct TextEntry {
  uint16_t result = 0;  // +4 (obj+0x0A): string handle the text goes to at the end; bit 15 = none
  uint16_t script = 0;  // +6 (obj+0x0C): raw script word posted at the end; 0 = none
  uint16_t unused = 0;  // +8 (obj+0x0E): never read
  uint8_t limit = 0;    // +10 low byte (obj+0x10): characters at most; 0 means 127
  bool digits = false;  // +10 high byte (obj+0x11): only '0'..'9'
};

// The run message the end of an entry posts (script, a1, 0); script 0 = none.
struct EntryEnd {
  uint16_t script = 0;
  uint16_t a1 = 0;  // constant 1 after Enter, constant 0 after Escape
};

class TextObjects {
 public:
  // Both must outlive this object; `vars` supplies a font height given as a variable.
  TextObjects(SceneStrings& strings, VarTable& vars) : strings_(strings), vars_(vars) {}

  // Null: objects keep no pixels. The rasterizer must outlive this object.
  void set_rasterizer(ITextRasterizer* r) { raster_ = r; }
  ITextRasterizer* rasterizer() const { return raster_; }

  // Reads the record and renders it. rec20 points at kTextRecordSize readable
  // bytes. An existing object is returned unchanged.
  TextObject* create(uint16_t index, const uint8_t* rec20);
  TextObject* get(uint16_t index);
  void destroy(uint16_t index);  // also drops the focus from it
  void clear();

  // Renders the object again with its current text, colour, font and flags; the
  // new bitmap replaces the old one in every user sprite (replace_in_users), then the old one is
  // freed. A failed render (or no rasterizer) changes nothing and returns false.
  bool render(uint16_t index);
  // Set the text / colour and render (TEXTPRINTF, text entry; TEXTSET).
  void set_text(uint16_t index, std::string text);
  void set_colour(uint16_t index, uint16_t colour);
  // SPRITEREPLACEBITMAP(old -> the object's image) on every user sprite.
  void replace_in_users(TextObject& t, const Bitmap* old);

  // Registers `s` once (an existing entry is dropped first). False when all
  // kMaxTextUsers entries are taken; remove_user removes it.
  bool add_user(uint16_t index, Sprite* s);
  void remove_user(uint16_t index, Sprite* s);

  SceneStrings& strings() { return strings_; }

  // The text-entry field (DAT_129e); 0 = none.
  uint16_t focus() const { return focus_; }
  // Only the focus: no editing state, no cursor (tests of what the focus gates).
  void set_focus(uint16_t index) { focus_ = index; }

  // Text entry (an editable text field). While a field is focused its text
  // ends in the cursor '_', as in the original; every edit renders the object again.
  // False when there is no such object. Keeps the text to restore on Escape,
  // appends the cursor, takes the focus and renders.
  bool begin_entry(uint16_t index, const TextEntry& e);
  // On the focused field (nothing without one): Enter drops the last character
  // (the cursor), Escape restores the text from begin_entry; the text is copied to the result
  // string, the object rendered and the focus dropped. Returns the run message to post.
  EntryEnd end_entry(bool escape);
  // Puts `c` in front of the cursor. False (MessageBeep) at the limit or for a
  // non-digit in a digits-only field.
  bool entry_insert(uint8_t c);
  // Backspace removes the character before the cursor (false when there is none),
  // Delete (`all`) empties the field. True when the text changed.
  bool entry_erase(bool all);

 private:
  SceneStrings& strings_;
  VarTable& vars_;
  ITextRasterizer* raster_ = nullptr;
  std::map<uint16_t, TextObject> objects_;
  uint16_t focus_ = 0;
  TextEntry entry_;     // the record words begin_entry keeps
  std::string backup_;  // the text to restore on Escape
};

// The cel view of a text object's image (null bmp if it has none).
BitmapView text_view(const TextObject& t);

}  // namespace tg
