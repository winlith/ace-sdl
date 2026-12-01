// The --trace log: one line per executed command and per stubbed service call, and a
// "scene <file>" line each time a scene file is loaded.
#pragma once

#include <cstdint>
#include <ostream>
#include <string_view>

namespace tg {

class TraceWriter {
 public:
  explicit TraceWriter(std::ostream& out) : out_(out) {}
  // "cmd #<res> <off as 4 lowercase hex digits> <MNEMONIC>" (the script lister's names; an unknown
  // opcode is "?? op=0x<op>").
  void command(uint16_t res, uint16_t off, uint16_t op);
  // A "svc <name> <args...>" line as the runtime formats it.
  void service(std::string_view line);

 private:
  std::ostream& out_;
};

}  // namespace tg
