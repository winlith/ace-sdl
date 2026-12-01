// Error-or-value type used instead of exceptions throughout the engine core.
#pragma once

#include <optional>
#include <string>
#include <utility>

namespace tg {

struct Error {
  std::string message;
};

template <class T>
class Result {
 public:
  static Result ok(T v) { return Result(std::move(v)); }
  static Result fail(std::string msg) { return Result(Error{std::move(msg)}); }
  // Implicit conversion from Error lets callers propagate: `return r.error();`
  Result(Error e) : err_(std::move(e)) {}

  bool ok() const { return val_.has_value(); }
  explicit operator bool() const { return ok(); }
  T& value() { return *val_; }
  const T& value() const { return *val_; }
  T&& take() { return std::move(*val_); }
  const Error& error() const { return err_; }

 private:
  explicit Result(T v) : val_(std::move(v)) {}
  std::optional<T> val_;
  Error err_;
};

template <>
class Result<void> {
 public:
  static Result success() { return Result(true, {}); }
  static Result fail(std::string msg) { return Result(false, Error{std::move(msg)}); }
  Result(Error e) : ok_(false), err_(std::move(e)) {}

  bool ok() const { return ok_; }
  explicit operator bool() const { return ok_; }
  const Error& error() const { return err_; }

 private:
  Result(bool ok, Error e) : ok_(ok), err_(std::move(e)) {}
  bool ok_;
  Error err_;
};

using Status = Result<void>;

}  // namespace tg
