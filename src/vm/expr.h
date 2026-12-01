// Expression byte-code interpreter. The value stack lives in the
// data segment at 0x06FE, like the original, because expressions pass raw addresses around.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/result.h"
#include "core/span.h"
#include "vm/data_segment.h"

namespace tg {

// Services an expression needs from the surrounding runtime.
class ExprHost {
 public:
  virtual ~ExprHost() = default;
  // `args` is a copy of the stack slice [arg0..argc-1]; changes are written back to the stack.
  virtual int16_t call_builtin(uint16_t id, Span<int16_t> args, uint16_t frame_words) = 0;
  virtual int16_t call_script(uint16_t res, Span<const int16_t> args, uint16_t frame_words) = 0;
  virtual void fatal(int code, std::string msg) = 0;
  virtual bool aborted() const = 0;
};

// Evaluates one expression. The stack starts at ds.sp (so nested evaluations from a call
// stack above their caller's values) and ds.sp is restored on every exit path.
Result<int16_t> eval_expr(DataSegment& ds, const uint8_t* code, size_t len, ExprHost& host);

}  // namespace tg
