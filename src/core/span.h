// Minimal std::span substitute (the project is C++17): a non-owning pointer + size view
// with the std::span member-function API (data(), size(), first(), subspan(), ...).
#pragma once

#include <cstddef>
#include <type_traits>
#include <vector>

namespace tg {

template <class T>
class Span {
 public:
  using element_type = T;
  using value_type = std::remove_cv_t<T>;
  using size_type = size_t;
  using pointer = T*;
  using reference = T&;
  using iterator = T*;

  Span() = default;
  Span(T* p, size_t n) : ptr_(p), n_(n) {}
  Span(std::vector<value_type>& v) : ptr_(v.data()), n_(v.size()) {}
  template <class U = T, class = std::enable_if_t<std::is_const<U>::value>>
  Span(const std::vector<value_type>& v) : ptr_(v.data()), n_(v.size()) {}
  template <class U, class = std::enable_if_t<std::is_const<T>::value && std::is_same<const U, T>::value>>
  Span(Span<U> o) : ptr_(o.data()), n_(o.size()) {}

  T* data() const { return ptr_; }
  size_t size() const { return n_; }
  size_t size_bytes() const { return n_ * sizeof(T); }
  bool empty() const { return n_ == 0; }
  T* begin() const { return ptr_; }
  T* end() const { return ptr_ + n_; }
  T& operator[](size_t i) const { return ptr_[i]; }
  T& front() const { return ptr_[0]; }
  T& back() const { return ptr_[n_ - 1]; }

  // Like std::span, the caller guarantees n <= size() and off <= size(); out-of-range
  // requests are clamped here instead of being undefined.
  Span first(size_t n) const { return Span(ptr_, n < n_ ? n : n_); }
  Span last(size_t n) const {
    if (n > n_) n = n_;
    return Span(ptr_ + (n_ - n), n);
  }
  Span subspan(size_t off) const {
    if (off > n_) off = n_;
    return Span(ptr_ + off, n_ - off);
  }
  Span subspan(size_t off, size_t n) const {
    if (off > n_) off = n_;
    if (n > n_ - off) n = n_ - off;
    return Span(ptr_ + off, n);
  }

 private:
  T* ptr_ = nullptr;
  size_t n_ = 0;
};

}  // namespace tg
