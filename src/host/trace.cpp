#include "host/trace.h"

#include <cstdio>

#include "vm/layout.h"

namespace tg {

void TraceWriter::command(uint16_t res, uint16_t off, uint16_t op) {
  char buf[64];
  if (const OpLayout* l = op_layout(op))
    std::snprintf(buf, sizeof buf, "cmd #%u %04x %s\n", unsigned(res), unsigned(off), l->name);
  else
    std::snprintf(buf, sizeof buf, "cmd #%u %04x ?? op=0x%02x\n", unsigned(res), unsigned(off),
                  unsigned(op));
  out_ << buf;
}

void TraceWriter::service(std::string_view line) {
  out_ << line << '\n';
}

}  // namespace tg
