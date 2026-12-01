#include "vm/layout.h"

#include <algorithm>
#include <iterator>

#include "vm/cmd.h"

namespace tg {
namespace {

struct Entry {
  uint16_t op;
  OpLayout layout;
};

// Sorted by opcode.
const Entry kTable[] = {
    {0x01, {"CALL", 0}},
    {0x02, {"LOAD", 0x04}},
    {0x03, {"UNLOAD", 0x04}},
    {0x04, {"HOTSPOT", 0x14}},
    {0x05, {"SETQUEUE", 0x08}},
    {0x06, {"BACKGROUND", 0x10}},
    {0x07, {"SPRCURSOR", 0x0A}},
    {0x08, {"PLAYWAVE", 0x1C}},
    {0x09, {"PLAYCD", 0x04}},
    {0x0A, {"FADEIN", 0x04}},
    {0x0B, {"FADEOUT", 0x04}},
    {0x0C, {"ONKEY", 0x0C}},
    {0x0D, {"EXIT", 0x02}},
    {0x0E, {"STOPCD", 0x04}},
    {0x0F, {"STOPWAVE", 0x08}},
    {0x10, {"CALC", 0x18}},
    {0x11, {"IFCALL", 0x0E}},
    {0x12, {"NEWSCENE", 0x14}},
    {0x13, {"SETTIMER", 0x0C}},
    {0x14, {"KILLTIMER", 0x06}},
    {0x15, {"LINK", 0x04}},
    {0x16, {"RANDOMRUN", 0x12}},
    {0x17, {"SEQRUN", 0x12}},
    {0x18, {"TRANSFER", 0x0C}},
    {0x19, {"BREAKLOOPS", 0x06}},
    {0x1A, {"SETQUEUE2", 0x06}},
    {0x1B, {"DEBUGSTR", 0x06}},
    {0x1C, {"SETLEVEL", 0x06}},
    {0x1D, {"ONACTIVATE", 0x04}},
    {0x1E, {"POST", 0x08}},
    {0x1F, {"CURSORMODE", 0x04}},
    {0x20, {"IFLOADED", 0x06}},
    {0x21, {"CONTACT", 0x12}},
    {0x22, {"RUNLIST", 0x0A}},
    {0x23, {"SET1306", 0x04}},
    {0x24, {"OFFSET", 0x08}},
    {0x25, {"GOTO", 0x04}},
    {0x26, {"IFCMP", 0x0A}},
    {0x27, {"ZOOM", 0x08}},
    {0x28, {"GETPOS", 0x08}},
    {0x29, {"TEXTPRINTF", 0x08}},
    {0x2A, {"CLIPBOX", 0x0A}},
    {0x2B, {"SWITCH", 0x0A}},
    {0x2C, {"STOP", 0x02}},
    {0x2D, {"NOP", 0x02}},
    {0x2E, {"RANDOM", 0x08}},
    {0x2F, {"GETKEY", 0x06}},
    {0x30, {"GETDATE", 0x0A}},
    {0x31, {"GETANGLE", 0x0C}},
    {0x32, {"BOXPOINT", 0x14}},
    {0x34, {"SAVEBITMAP", 0x08}},
    {0x35, {"MUTE", 0x04}},
    {0x36, {"TEXTFOCUS", 0x0C}},
    {0x37, {"GETBOUNDS", 0x0C}},
    {0x38, {"SPRINTF", 0x20}},
    {0x39, {"STRCMP", 0x08}},
    {0x3A, {"STRCMPI", 0x08}},
    {0x3B, {"PROFILEGET", 0x0A}},
    {0x3C, {"PROFILESET", 0x0A}},
    {0x3D, {"BROWSE", 0x16}},
    {0x3E, {"INTERSECT", 0x16}},
    {0x3F, {"SETPOS", 0x08}},
    {0x40, {"SETINPUTFILTER", 0x04}},
    {0x41, {"COS", 0x06}},
    {0x42, {"SIN", 0x06}},
    {0x43, {"PROFILEFLUSH", 0x04}},
    {0x44, {"ISVISIBLE", 0x06}},
    {0x45, {"COPYSAVE", 0x02}},
    {0x46, {"GETTIME", 0x0A}},
    {0x47, {"COMPTOBKG", 0x06}},
    {0x48, {"SETSLOT", 0x06}},
    {0x49, {"SETCURSORPOS", 0x06}},
    {0x4B, {"GETCELS", 0x18}},
    {0x4C, {"EXPR", 0}},
    {0x4D, {"IF", 0}},
    {0x4E, {"SWITCHX", 0}},
    {0x4F, {"WHILE", 0}},
    {0x50, {"PLAYMIDI", 0x0A}},
    {0x51, {"STOPMIDI", 0x04}},
    {0x52, {"PLR_52", 0x10}},
    {0x53, {"PLR_53", 0x0A}},
    {0x54, {"PLR_SETSCRIPT", 0x06}},
    {0x55, {"PLR_55", 0x08}},
    {0x56, {"PLR_56", 0x10}},
    {0x57, {"PLR_57", 0x06}},
    {0x58, {"PLR_GET", 0x0A}},
    {0x59, {"RETURN", 0}},
    {0x5C, {"SETMIDI", 0x0E}},
    {0x5D, {"VOLUME", 0x04}},
    {0x5E, {"TEXTSET", 0x06}},
    {0x60, {"PALETTE", 0x04}},
    {0x61, {"PALCHANGE", 0x0C}},
    {0x6A, {"DBGLINE", 0x04}},
    {0x71, {"CASE", 0x06}},
    {0x77, {"SETNEXTSCENE", 0x12}},
    {0x8D, {"DBGFILE", 0x06}},
    {0x8F, {"NOP6", 0x06}},
};

enum : uint16_t {
  kCall = 0x01,
  kExpr = 0x4C,
  kIf = 0x4D,
  kSwitchX = 0x4E,
  kWhile = 0x4F,
  kReturn = 0x59,
};

}  // namespace

const OpLayout* op_layout(uint16_t op) {
  const Entry* e = std::lower_bound(std::begin(kTable), std::end(kTable), op,
                                    [](const Entry& x, uint16_t v) { return x.op < v; });
  return e != std::end(kTable) && e->op == op ? &e->layout : nullptr;
}

Result<uint16_t> cmd_length(const uint8_t* p, size_t avail) {
  CmdView c{p, avail};
  if (avail < 2) return Error{"command: truncated opcode"};
  uint16_t op = c.op();
  const OpLayout* l = op_layout(op);
  if (!l) return Error{"command: unknown opcode"};

  size_t len = l->size;
  size_t header = 2;  // smallest record this opcode can legitimately have
  switch (op) {
    case kCall:
      header = 6;
      if (avail < header) return Error{"CALL: truncated header"};
      len = (size_t(c.b(5)) + 3) * 2;
      break;
    case kExpr:
    case kReturn:
      header = 4;
      if (avail < header) return Error{"command: truncated length word"};
      len = c.w(2);
      break;
    case kSwitchX:
      header = 10;
      if (avail < 4) return Error{"SWITCHX: truncated length word"};
      len = c.w(2);
      break;
    case kIf:
    case kWhile:
      header = 6;
      if (avail < header) return Error{"command: truncated length word"};
      len = c.w(4);
      break;
    default:
      header = len;
      break;
  }
  if (len < header) return Error{"command: record shorter than its header"};
  if (len > avail) return Error{"command: record exceeds the available bytes"};
  return Result<uint16_t>::ok(uint16_t(len));
}

}  // namespace tg
