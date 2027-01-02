#pragma once
#include "lnav_ffi.hh"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#if __cplusplus >= 201703L
#include <string_view>
#endif
#if __cplusplus >= 202002L
#include <ranges>
#endif

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
#endif // __clang__

namespace rust {
inline namespace cxxbridge1 {
// #include "rust/cxx.h"

#ifndef CXXBRIDGE1_PANIC
#define CXXBRIDGE1_PANIC
template <typename Exception>
void panic [[noreturn]] (const char *msg);
#endif // CXXBRIDGE1_PANIC

struct unsafe_bitcopy_t;

namespace {
template <typename T>
class impl;
} // namespace

template <typename T>
::std::size_t size_of();
template <typename T>
::std::size_t align_of();

#ifndef CXXBRIDGE1_RUST_STRING
#define CXXBRIDGE1_RUST_STRING
class String final {
public:
  String() noexcept;
  String(const String &) noexcept;
  String(String &&) noexcept;
  ~String() noexcept;

  String(const std::string &);
  String(const char *);
  String(const char *, std::size_t);
  String(const char16_t *);
  String(const char16_t *, std::size_t);
#ifdef __cpp_char8_t
  String(const char8_t *s);
  String(const char8_t *s, std::size_t len);
#endif

  static String lossy(const std::string &) noexcept;
  static String lossy(const char *) noexcept;
  static String lossy(const char *, std::size_t) noexcept;
  static String lossy(const char16_t *) noexcept;
  static String lossy(const char16_t *, std::size_t) noexcept;

  String &operator=(const String &) & noexcept;
  String &operator=(String &&) & noexcept;

  explicit operator std::string() const;

  const char *data() const noexcept;
  char *data() noexcept;

  std::size_t size() const noexcept;
  std::size_t length() const noexcept;
  bool empty() const noexcept;

  const char *c_str() noexcept;

  std::size_t capacity() const noexcept;
  void reserve(size_t new_cap) noexcept;

  using iterator = char *;
  iterator begin() noexcept;
  iterator end() noexcept;

  using const_iterator = const char *;
  const_iterator begin() const noexcept;
  const_iterator end() const noexcept;
  const_iterator cbegin() const noexcept;
  const_iterator cend() const noexcept;

  bool operator==(const String &) const noexcept;
  bool operator!=(const String &) const noexcept;
  bool operator<(const String &) const noexcept;
  bool operator<=(const String &) const noexcept;
  bool operator>(const String &) const noexcept;
  bool operator>=(const String &) const noexcept;

  void swap(String &) noexcept;

  String(unsafe_bitcopy_t, const String &) noexcept;

private:
  struct lossy_t;
  String(lossy_t, const char *, std::size_t) noexcept;
  String(lossy_t, const char16_t *, std::size_t) noexcept;
  friend void swap(String &lhs, String &rhs) noexcept { lhs.swap(rhs); }

  std::array<std::uintptr_t, 3> repr;
};
#endif // CXXBRIDGE1_RUST_STRING

#ifndef CXXBRIDGE1_RUST_STR
#define CXXBRIDGE1_RUST_STR
class Str final {
public:
  Str() noexcept;
  Str(const String &) noexcept;
  Str(const std::string &);
  Str(const char *);
  Str(const char *, std::size_t);

  Str &operator=(const Str &) & noexcept = default;

  explicit operator std::string() const;
#if __cplusplus >= 201703L
  explicit operator std::string_view() const;
#endif

  const char *data() const noexcept;
  std::size_t size() const noexcept;
  std::size_t length() const noexcept;
  bool empty() const noexcept;

  Str(const Str &) noexcept = default;
  ~Str() noexcept = default;

  using iterator = const char *;
  using const_iterator = const char *;
  const_iterator begin() const noexcept;
  const_iterator end() const noexcept;
  const_iterator cbegin() const noexcept;
  const_iterator cend() const noexcept;

  bool operator==(const Str &) const noexcept;
  bool operator!=(const Str &) const noexcept;
  bool operator<(const Str &) const noexcept;
  bool operator<=(const Str &) const noexcept;
  bool operator>(const Str &) const noexcept;
  bool operator>=(const Str &) const noexcept;

  void swap(Str &) noexcept;

private:
  class uninit;
  Str(uninit) noexcept;
  friend impl<Str>;

  std::array<std::uintptr_t, 2> repr;
};
#endif // CXXBRIDGE1_RUST_STR

#ifndef CXXBRIDGE1_RUST_SLICE
#define CXXBRIDGE1_RUST_SLICE
namespace detail {
template <bool>
struct copy_assignable_if {};

template <>
struct copy_assignable_if<false> {
  copy_assignable_if() noexcept = default;
  copy_assignable_if(const copy_assignable_if &) noexcept = default;
  copy_assignable_if &operator=(const copy_assignable_if &) & noexcept = delete;
  copy_assignable_if &operator=(copy_assignable_if &&) & noexcept = default;
};
} // namespace detail

template <typename T>
class Slice final
    : private detail::copy_assignable_if<std::is_const<T>::value> {
public:
  using value_type = T;

  Slice() noexcept;
  Slice(T *, std::size_t count) noexcept;

  template <typename C>
  explicit Slice(C &c) : Slice(c.data(), c.size()) {}

  Slice &operator=(const Slice<T> &) & noexcept = default;
  Slice &operator=(Slice<T> &&) & noexcept = default;

  T *data() const noexcept;
  std::size_t size() const noexcept;
  std::size_t length() const noexcept;
  bool empty() const noexcept;

  T &operator[](std::size_t n) const noexcept;
  T &at(std::size_t n) const;
  T &front() const noexcept;
  T &back() const noexcept;

  Slice(const Slice<T> &) noexcept = default;
  ~Slice() noexcept = default;

  class iterator;
  iterator begin() const noexcept;
  iterator end() const noexcept;

  void swap(Slice &) noexcept;

private:
  class uninit;
  Slice(uninit) noexcept;
  friend impl<Slice>;
  friend void sliceInit(void *, const void *, std::size_t) noexcept;
  friend void *slicePtr(const void *) noexcept;
  friend std::size_t sliceLen(const void *) noexcept;

  std::array<std::uintptr_t, 2> repr;
};

#ifdef __cpp_deduction_guides
template <typename C>
explicit Slice(C &c)
    -> Slice<std::remove_reference_t<decltype(*std::declval<C>().data())>>;
#endif // __cpp_deduction_guides

template <typename T>
class Slice<T>::iterator final {
public:
#if __cplusplus >= 202002L
  using iterator_category = std::contiguous_iterator_tag;
#else
  using iterator_category = std::random_access_iterator_tag;
#endif
  using value_type = T;
  using difference_type = std::ptrdiff_t;
  using pointer = typename std::add_pointer<T>::type;
  using reference = typename std::add_lvalue_reference<T>::type;

  reference operator*() const noexcept;
  pointer operator->() const noexcept;
  reference operator[](difference_type) const noexcept;

  iterator &operator++() noexcept;
  iterator operator++(int) noexcept;
  iterator &operator--() noexcept;
  iterator operator--(int) noexcept;

  iterator &operator+=(difference_type) noexcept;
  iterator &operator-=(difference_type) noexcept;
  iterator operator+(difference_type) const noexcept;
  friend inline iterator operator+(difference_type lhs, iterator rhs) noexcept {
    return rhs + lhs;
  }
  iterator operator-(difference_type) const noexcept;
  difference_type operator-(const iterator &) const noexcept;

  bool operator==(const iterator &) const noexcept;
  bool operator!=(const iterator &) const noexcept;
  bool operator<(const iterator &) const noexcept;
  bool operator<=(const iterator &) const noexcept;
  bool operator>(const iterator &) const noexcept;
  bool operator>=(const iterator &) const noexcept;

private:
  friend class Slice;
  void *pos;
  std::size_t stride;
};

template <typename T>
Slice<T>::Slice() noexcept {
  sliceInit(this, reinterpret_cast<void *>(align_of<T>()), 0);
}

template <typename T>
Slice<T>::Slice(T *s, std::size_t count) noexcept {
  assert(s != nullptr || count == 0);
  sliceInit(this,
            s == nullptr && count == 0
                ? reinterpret_cast<void *>(align_of<T>())
                : const_cast<typename std::remove_const<T>::type *>(s),
            count);
}

template <typename T>
T *Slice<T>::data() const noexcept {
  return reinterpret_cast<T *>(slicePtr(this));
}

template <typename T>
std::size_t Slice<T>::size() const noexcept {
  return sliceLen(this);
}

template <typename T>
std::size_t Slice<T>::length() const noexcept {
  return this->size();
}

template <typename T>
bool Slice<T>::empty() const noexcept {
  return this->size() == 0;
}

template <typename T>
T &Slice<T>::operator[](std::size_t n) const noexcept {
  assert(n < this->size());
  auto ptr = static_cast<char *>(slicePtr(this)) + size_of<T>() * n;
  return *reinterpret_cast<T *>(ptr);
}

template <typename T>
T &Slice<T>::at(std::size_t n) const {
  if (n >= this->size()) {
    panic<std::out_of_range>("rust::Slice index out of range");
  }
  return (*this)[n];
}

template <typename T>
T &Slice<T>::front() const noexcept {
  assert(!this->empty());
  return (*this)[0];
}

template <typename T>
T &Slice<T>::back() const noexcept {
  assert(!this->empty());
  return (*this)[this->size() - 1];
}

template <typename T>
typename Slice<T>::iterator::reference
Slice<T>::iterator::operator*() const noexcept {
  return *static_cast<T *>(this->pos);
}

template <typename T>
typename Slice<T>::iterator::pointer
Slice<T>::iterator::operator->() const noexcept {
  return static_cast<T *>(this->pos);
}

template <typename T>
typename Slice<T>::iterator::reference Slice<T>::iterator::operator[](
    typename Slice<T>::iterator::difference_type n) const noexcept {
  auto ptr = static_cast<char *>(this->pos) + this->stride * n;
  return *reinterpret_cast<T *>(ptr);
}

template <typename T>
typename Slice<T>::iterator &Slice<T>::iterator::operator++() noexcept {
  this->pos = static_cast<char *>(this->pos) + this->stride;
  return *this;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::iterator::operator++(int) noexcept {
  auto ret = iterator(*this);
  this->pos = static_cast<char *>(this->pos) + this->stride;
  return ret;
}

template <typename T>
typename Slice<T>::iterator &Slice<T>::iterator::operator--() noexcept {
  this->pos = static_cast<char *>(this->pos) - this->stride;
  return *this;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::iterator::operator--(int) noexcept {
  auto ret = iterator(*this);
  this->pos = static_cast<char *>(this->pos) - this->stride;
  return ret;
}

template <typename T>
typename Slice<T>::iterator &Slice<T>::iterator::operator+=(
    typename Slice<T>::iterator::difference_type n) noexcept {
  this->pos = static_cast<char *>(this->pos) + this->stride * n;
  return *this;
}

template <typename T>
typename Slice<T>::iterator &Slice<T>::iterator::operator-=(
    typename Slice<T>::iterator::difference_type n) noexcept {
  this->pos = static_cast<char *>(this->pos) - this->stride * n;
  return *this;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::iterator::operator+(
    typename Slice<T>::iterator::difference_type n) const noexcept {
  auto ret = iterator(*this);
  ret.pos = static_cast<char *>(this->pos) + this->stride * n;
  return ret;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::iterator::operator-(
    typename Slice<T>::iterator::difference_type n) const noexcept {
  auto ret = iterator(*this);
  ret.pos = static_cast<char *>(this->pos) - this->stride * n;
  return ret;
}

template <typename T>
typename Slice<T>::iterator::difference_type
Slice<T>::iterator::operator-(const iterator &other) const noexcept {
  auto diff = std::distance(static_cast<char *>(other.pos),
                            static_cast<char *>(this->pos));
  return diff / static_cast<typename Slice<T>::iterator::difference_type>(
                    this->stride);
}

template <typename T>
bool Slice<T>::iterator::operator==(const iterator &other) const noexcept {
  return this->pos == other.pos;
}

template <typename T>
bool Slice<T>::iterator::operator!=(const iterator &other) const noexcept {
  return this->pos != other.pos;
}

template <typename T>
bool Slice<T>::iterator::operator<(const iterator &other) const noexcept {
  return this->pos < other.pos;
}

template <typename T>
bool Slice<T>::iterator::operator<=(const iterator &other) const noexcept {
  return this->pos <= other.pos;
}

template <typename T>
bool Slice<T>::iterator::operator>(const iterator &other) const noexcept {
  return this->pos > other.pos;
}

template <typename T>
bool Slice<T>::iterator::operator>=(const iterator &other) const noexcept {
  return this->pos >= other.pos;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::begin() const noexcept {
  iterator it;
  it.pos = slicePtr(this);
  it.stride = size_of<T>();
  return it;
}

template <typename T>
typename Slice<T>::iterator Slice<T>::end() const noexcept {
  iterator it = this->begin();
  it.pos = static_cast<char *>(it.pos) + it.stride * this->size();
  return it;
}

template <typename T>
void Slice<T>::swap(Slice &rhs) noexcept {
  std::swap(*this, rhs);
}
#endif // CXXBRIDGE1_RUST_SLICE

#ifndef CXXBRIDGE1_RUST_BOX
#define CXXBRIDGE1_RUST_BOX
template <typename T>
class Box final {
public:
  using element_type = T;
  using const_pointer =
      typename std::add_pointer<typename std::add_const<T>::type>::type;
  using pointer = typename std::add_pointer<T>::type;

  Box() = delete;
  Box(Box &&) noexcept;
  ~Box() noexcept;

  explicit Box(const T &);
  explicit Box(T &&);

  Box &operator=(Box &&) & noexcept;

  const T *operator->() const noexcept;
  const T &operator*() const noexcept;
  T *operator->() noexcept;
  T &operator*() noexcept;

  template <typename... Fields>
  static Box in_place(Fields &&...);

  void swap(Box &) noexcept;

  static Box from_raw(T *) noexcept;

  T *into_raw() noexcept;

  /* Deprecated */ using value_type = element_type;

private:
  class uninit;
  class allocation;
  Box(uninit) noexcept;
  void drop() noexcept;

  friend void swap(Box &lhs, Box &rhs) noexcept { lhs.swap(rhs); }

  T *ptr;
};

template <typename T>
class Box<T>::uninit {};

template <typename T>
class Box<T>::allocation {
  static T *alloc() noexcept;
  static void dealloc(T *) noexcept;

public:
  allocation() noexcept : ptr(alloc()) {}
  ~allocation() noexcept {
    if (this->ptr) {
      dealloc(this->ptr);
    }
  }
  T *ptr;
};

template <typename T>
Box<T>::Box(Box &&other) noexcept : ptr(other.ptr) {
  other.ptr = nullptr;
}

template <typename T>
Box<T>::Box(const T &val) {
  allocation alloc;
  ::new (alloc.ptr) T(val);
  this->ptr = alloc.ptr;
  alloc.ptr = nullptr;
}

template <typename T>
Box<T>::Box(T &&val) {
  allocation alloc;
  ::new (alloc.ptr) T(std::move(val));
  this->ptr = alloc.ptr;
  alloc.ptr = nullptr;
}

template <typename T>
Box<T>::~Box() noexcept {
  if (this->ptr) {
    this->drop();
  }
}

template <typename T>
Box<T> &Box<T>::operator=(Box &&other) & noexcept {
  if (this->ptr) {
    this->drop();
  }
  this->ptr = other.ptr;
  other.ptr = nullptr;
  return *this;
}

template <typename T>
const T *Box<T>::operator->() const noexcept {
  return this->ptr;
}

template <typename T>
const T &Box<T>::operator*() const noexcept {
  return *this->ptr;
}

template <typename T>
T *Box<T>::operator->() noexcept {
  return this->ptr;
}

template <typename T>
T &Box<T>::operator*() noexcept {
  return *this->ptr;
}

template <typename T>
template <typename... Fields>
Box<T> Box<T>::in_place(Fields &&...fields) {
  allocation alloc;
  auto ptr = alloc.ptr;
  ::new (ptr) T{std::forward<Fields>(fields)...};
  alloc.ptr = nullptr;
  return from_raw(ptr);
}

template <typename T>
void Box<T>::swap(Box &rhs) noexcept {
  using std::swap;
  swap(this->ptr, rhs.ptr);
}

template <typename T>
Box<T> Box<T>::from_raw(T *raw) noexcept {
  Box box = uninit{};
  box.ptr = raw;
  return box;
}

template <typename T>
T *Box<T>::into_raw() noexcept {
  T *raw = this->ptr;
  this->ptr = nullptr;
  return raw;
}

template <typename T>
Box<T>::Box(uninit) noexcept {}
#endif // CXXBRIDGE1_RUST_BOX

#ifndef CXXBRIDGE1_RUST_BITCOPY_T
#define CXXBRIDGE1_RUST_BITCOPY_T
struct unsafe_bitcopy_t final {
  explicit unsafe_bitcopy_t() = default;
};
#endif // CXXBRIDGE1_RUST_BITCOPY_T

#ifndef CXXBRIDGE1_RUST_VEC
#define CXXBRIDGE1_RUST_VEC
template <typename T>
class Vec final {
public:
  using value_type = T;

  Vec() noexcept;
  Vec(std::initializer_list<T>);
  Vec(const Vec &);
  Vec(Vec &&) noexcept;
  ~Vec() noexcept;

  Vec &operator=(Vec &&) & noexcept;
  Vec &operator=(const Vec &) &;

  std::size_t size() const noexcept;
  bool empty() const noexcept;
  const T *data() const noexcept;
  T *data() noexcept;
  std::size_t capacity() const noexcept;

  const T &operator[](std::size_t n) const noexcept;
  const T &at(std::size_t n) const;
  const T &front() const noexcept;
  const T &back() const noexcept;

  T &operator[](std::size_t n) noexcept;
  T &at(std::size_t n);
  T &front() noexcept;
  T &back() noexcept;

  void reserve(std::size_t new_cap);
  void push_back(const T &value);
  void push_back(T &&value);
  template <typename... Args>
  void emplace_back(Args &&...args);
  void truncate(std::size_t len);
  void clear();

  using iterator = typename Slice<T>::iterator;
  iterator begin() noexcept;
  iterator end() noexcept;

  using const_iterator = typename Slice<const T>::iterator;
  const_iterator begin() const noexcept;
  const_iterator end() const noexcept;
  const_iterator cbegin() const noexcept;
  const_iterator cend() const noexcept;

  void swap(Vec &) noexcept;

  Vec(unsafe_bitcopy_t, const Vec &) noexcept;

private:
  void reserve_total(std::size_t new_cap) noexcept;
  void set_len(std::size_t len) noexcept;
  void drop() noexcept;

  friend void swap(Vec &lhs, Vec &rhs) noexcept { lhs.swap(rhs); }

  std::array<std::uintptr_t, 3> repr;
};

template <typename T>
Vec<T>::Vec(std::initializer_list<T> init) : Vec{} {
  this->reserve_total(init.size());
  std::move(init.begin(), init.end(), std::back_inserter(*this));
}

template <typename T>
Vec<T>::Vec(const Vec &other) : Vec() {
  this->reserve_total(other.size());
  std::copy(other.begin(), other.end(), std::back_inserter(*this));
}

template <typename T>
Vec<T>::Vec(Vec &&other) noexcept : repr(other.repr) {
  new (&other) Vec();
}

template <typename T>
Vec<T>::~Vec() noexcept {
  this->drop();
}

template <typename T>
Vec<T> &Vec<T>::operator=(Vec &&other) & noexcept {
  this->drop();
  this->repr = other.repr;
  new (&other) Vec();
  return *this;
}

template <typename T>
Vec<T> &Vec<T>::operator=(const Vec &other) & {
  if (this != &other) {
    this->drop();
    new (this) Vec(other);
  }
  return *this;
}

template <typename T>
bool Vec<T>::empty() const noexcept {
  return this->size() == 0;
}

template <typename T>
const T &Vec<T>::operator[](std::size_t n) const noexcept {
  assert(n < this->size());
  auto data = reinterpret_cast<const char *>(this->data());
  return *reinterpret_cast<const T *>(data + n * size_of<T>());
}

template <typename T>
const T &Vec<T>::at(std::size_t n) const {
  if (n >= this->size()) {
    panic<std::out_of_range>("rust::Vec index out of range");
  }
  return (*this)[n];
}

template <typename T>
const T &Vec<T>::front() const noexcept {
  assert(!this->empty());
  return (*this)[0];
}

template <typename T>
const T &Vec<T>::back() const noexcept {
  assert(!this->empty());
  return (*this)[this->size() - 1];
}

template <typename T>
T &Vec<T>::operator[](std::size_t n) noexcept {
  assert(n < this->size());
  auto data = reinterpret_cast<char *>(this->data());
  return *reinterpret_cast<T *>(data + n * size_of<T>());
}

template <typename T>
T &Vec<T>::at(std::size_t n) {
  if (n >= this->size()) {
    panic<std::out_of_range>("rust::Vec index out of range");
  }
  return (*this)[n];
}

template <typename T>
T &Vec<T>::front() noexcept {
  assert(!this->empty());
  return (*this)[0];
}

template <typename T>
T &Vec<T>::back() noexcept {
  assert(!this->empty());
  return (*this)[this->size() - 1];
}

template <typename T>
void Vec<T>::reserve(std::size_t new_cap) {
  this->reserve_total(new_cap);
}

template <typename T>
void Vec<T>::push_back(const T &value) {
  this->emplace_back(value);
}

template <typename T>
void Vec<T>::push_back(T &&value) {
  this->emplace_back(std::move(value));
}

template <typename T>
template <typename... Args>
void Vec<T>::emplace_back(Args &&...args) {
  auto size = this->size();
  this->reserve_total(size + 1);
  ::new (reinterpret_cast<T *>(reinterpret_cast<char *>(this->data()) +
                               size * size_of<T>()))
      T(std::forward<Args>(args)...);
  this->set_len(size + 1);
}

template <typename T>
void Vec<T>::clear() {
  this->truncate(0);
}

template <typename T>
typename Vec<T>::iterator Vec<T>::begin() noexcept {
  return Slice<T>(this->data(), this->size()).begin();
}

template <typename T>
typename Vec<T>::iterator Vec<T>::end() noexcept {
  return Slice<T>(this->data(), this->size()).end();
}

template <typename T>
typename Vec<T>::const_iterator Vec<T>::begin() const noexcept {
  return this->cbegin();
}

template <typename T>
typename Vec<T>::const_iterator Vec<T>::end() const noexcept {
  return this->cend();
}

template <typename T>
typename Vec<T>::const_iterator Vec<T>::cbegin() const noexcept {
  return Slice<const T>(this->data(), this->size()).begin();
}

template <typename T>
typename Vec<T>::const_iterator Vec<T>::cend() const noexcept {
  return Slice<const T>(this->data(), this->size()).end();
}

template <typename T>
void Vec<T>::swap(Vec &rhs) noexcept {
  using std::swap;
  swap(this->repr, rhs.repr);
}

template <typename T>
Vec<T>::Vec(unsafe_bitcopy_t, const Vec &bits) noexcept : repr(bits.repr) {}
#endif // CXXBRIDGE1_RUST_VEC

#ifndef CXXBRIDGE1_RUST_OPAQUE
#define CXXBRIDGE1_RUST_OPAQUE
class Opaque {
public:
  Opaque() = delete;
  Opaque(const Opaque &) = delete;
  ~Opaque() = delete;
};
#endif // CXXBRIDGE1_RUST_OPAQUE

#ifndef CXXBRIDGE1_IS_COMPLETE
#define CXXBRIDGE1_IS_COMPLETE
namespace detail {
namespace {
template <typename T, typename = std::size_t>
struct is_complete : std::false_type {};
template <typename T>
struct is_complete<T, decltype(sizeof(T))> : std::true_type {};
} // namespace
} // namespace detail
#endif // CXXBRIDGE1_IS_COMPLETE

#ifndef CXXBRIDGE1_LAYOUT
#define CXXBRIDGE1_LAYOUT
class layout {
  template <typename T>
  friend std::size_t size_of();
  template <typename T>
  friend std::size_t align_of();
  template <typename T>
  static typename std::enable_if<std::is_base_of<Opaque, T>::value,
                                 std::size_t>::type
  do_size_of() {
    return T::layout::size();
  }
  template <typename T>
  static typename std::enable_if<!std::is_base_of<Opaque, T>::value,
                                 std::size_t>::type
  do_size_of() {
    return sizeof(T);
  }
  template <typename T>
  static
      typename std::enable_if<detail::is_complete<T>::value, std::size_t>::type
      size_of() {
    return do_size_of<T>();
  }
  template <typename T>
  static typename std::enable_if<std::is_base_of<Opaque, T>::value,
                                 std::size_t>::type
  do_align_of() {
    return T::layout::align();
  }
  template <typename T>
  static typename std::enable_if<!std::is_base_of<Opaque, T>::value,
                                 std::size_t>::type
  do_align_of() {
    return alignof(T);
  }
  template <typename T>
  static
      typename std::enable_if<detail::is_complete<T>::value, std::size_t>::type
      align_of() {
    return do_align_of<T>();
  }
};

template <typename T>
std::size_t size_of() {
  return layout::size_of<T>();
}

template <typename T>
std::size_t align_of() {
  return layout::align_of<T>();
}
#endif // CXXBRIDGE1_LAYOUT
} // namespace cxxbridge1
} // namespace rust

#if __cplusplus >= 201402L
#define CXX_DEFAULT_VALUE(value) = value
#else
#define CXX_DEFAULT_VALUE(value)
#endif

namespace lnav_rs_ext {
  struct ExtError;
  enum class Status : ::std::uint8_t;
  struct ExtProgress;
  struct Options;
  struct SourceTreeElement;
  enum class MessageKind : ::std::uint8_t;
  struct Message;
  struct CompileResult2;
  struct FindLogOptions;
  struct StatementSrc;
  struct FindLogResultJson;
  struct ScriptVar;
  struct VarPair;
  struct SourceDetails;
  struct FindLogResult;
  struct ViewStates;
  struct PollInput;
  struct OpenRequest;
  struct LogIndexChange;
  struct LogIndexState;
  struct LoadingSubtask;
  struct LoadingState;
  struct PollResult;
  struct ExecSnippet;
  struct ExecError;
  struct ExecResult;
  enum class StatementChange : ::std::uint8_t;
  enum class StmtLevel : ::std::uint8_t;
  enum class LnavLogLevel : ::std::uint8_t;
  using char_arena = ::lnav_rs_ext::char_arena;
  struct StartExtResult;
  struct SourceLanguageExtension;
  struct StatementChanges;
}

namespace lnav_rs_ext {
#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtError
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtError
struct ExtError final {
  ::rust::String error;
  ::rust::String source;
  ::rust::String help;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtError

#ifndef CXXBRIDGE1_ENUM_lnav_rs_ext$Status
#define CXXBRIDGE1_ENUM_lnav_rs_ext$Status
enum class Status : ::std::uint8_t {
  idle = 0,
  working = 1,
};
#endif // CXXBRIDGE1_ENUM_lnav_rs_ext$Status

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtProgress
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtProgress
struct ExtProgress final {
  ::rust::String id;
  ::lnav_rs_ext::Status status;
  ::std::uint64_t status_change_time CXX_DEFAULT_VALUE(0);
  ::std::size_t version CXX_DEFAULT_VALUE(0);
  ::rust::String current_step;
  ::std::uint64_t completed CXX_DEFAULT_VALUE(0);
  ::std::uint64_t total CXX_DEFAULT_VALUE(0);
  ::rust::Vec<::lnav_rs_ext::ExtError> messages;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ExtProgress

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$Options
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$Options
struct Options final {
  bool format CXX_DEFAULT_VALUE(false);
  ::rust::String target;
  bool signature_comment CXX_DEFAULT_VALUE(false);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$Options

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceTreeElement
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceTreeElement
struct SourceTreeElement final {
  ::rust::String path;
  ::rust::String content;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceTreeElement

#ifndef CXXBRIDGE1_ENUM_lnav_rs_ext$MessageKind
#define CXXBRIDGE1_ENUM_lnav_rs_ext$MessageKind
enum class MessageKind : ::std::uint8_t {
  Error = 0,
  Warning = 1,
  Lint = 2,
};
#endif // CXXBRIDGE1_ENUM_lnav_rs_ext$MessageKind

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$Message
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$Message
struct Message final {
  ::lnav_rs_ext::MessageKind kind;
  ::rust::String code;
  ::rust::String reason;
  ::rust::Vec<::rust::String> hints;
  ::rust::String display;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$Message

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$CompileResult2
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$CompileResult2
struct CompileResult2 final {
  ::rust::String output;
  ::rust::Vec<::lnav_rs_ext::Message> messages;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$CompileResult2

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogOptions
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogOptions
struct FindLogOptions final {
  bool extract_variables CXX_DEFAULT_VALUE(false);
  // Whether to copy the statement's pattern, which a caller that only
  // wants the schema doesn't read.
  bool pattern CXX_DEFAULT_VALUE(false);
  bool fallback CXX_DEFAULT_VALUE(false);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogOptions

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementSrc
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementSrc
// A statement's source details, from log_statement_src(), with its
// strings in the arena the caller passed.
struct StatementSrc final {
  // Whether the statement was found; the rest is empty when not.
  bool found CXX_DEFAULT_VALUE(false);
  // The details as JSON, like log_stmt_src.
  ::string_fragment json;
  // The file and line from the details, so they needn't be parsed.
  ::string_fragment file;
  ::std::size_t begin_line CXX_DEFAULT_VALUE(0);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementSrc

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResultJson
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResultJson
// A statement found for a message, with its strings in the arena the
// caller passed, so they are valid until it is reset or rolled back.  Its
// source details aren't here: most matches are of a statement the caller
// has seen, so log_statement_src() gives them from the schema, once.
struct FindLogResultJson final {
  // Whether a statement was found; the rest is empty when not.
  bool found CXX_DEFAULT_VALUE(false);
  // Empty unless it was asked for (`FindLogOptions::pattern`).
  ::string_fragment pattern;
  // The values of the statement's variables as a JSON array, empty
  // unless they were asked for (`FindLogOptions::extract_variables`).
  ::string_fragment variables;
  // The statement's level, when it explains enough of the message to
  // be good evidence for the message's level, or `unknown`, like for
  // a statement that is almost all placeholders, such as `"%s: %s"`,
  // or a `printf()`.  For a log without levels, like dmesg's.
  ::lnav_rs_ext::StmtLevel level;
  // log2src's ID for the statement, written out: the log_stmt_schema of its
  // messages, which find_log_statement_by_schema_json() takes.
  ::string_fragment schema;
  // Whether the statement was found by reading the message in pieces,
  // like after a prefix no statement made, so the match depends on other
  // statements too, see StatementChange.  Always false from
  // find_log_statement_by_schema_json().
  bool from_reading CXX_DEFAULT_VALUE(false);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResultJson

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ScriptVar
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ScriptVar
// A variable for a script from outside of lnav.
struct ScriptVar final {
  ::rust::String name;
  ::rust::String value;
  // The value is in Base64, as headers have it.
  bool base64 CXX_DEFAULT_VALUE(false);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ScriptVar

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$VarPair
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$VarPair
struct VarPair final {
  ::rust::String expr;
  ::rust::String value;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$VarPair

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceDetails
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceDetails
struct SourceDetails final {
  ::rust::String file;
  ::std::size_t begin_line CXX_DEFAULT_VALUE(0);
  ::std::size_t end_line CXX_DEFAULT_VALUE(0);
  ::rust::String name;
  ::rust::String qualified_name;
  // The start byte of the innermost block containing the statement.
  ::std::uint32_t block_id CXX_DEFAULT_VALUE(0);
  ::rust::Str language;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceDetails

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResult
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResult
struct FindLogResult final {
  ::lnav_rs_ext::SourceDetails src;
  // log2src's ID for the statement, written out, like `FindLogResultJson::schema`;
  // empty for one that isn't matched to messages.
  ::rust::String schema;
  ::rust::String pattern;
  // The statement's level, or `unknown` if log2src could not tell,
  // like for a `printf()`.
  ::lnav_rs_ext::StmtLevel level;
  ::rust::Vec<::lnav_rs_ext::VarPair> variables;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$FindLogResult

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ViewStates
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ViewStates
struct ViewStates final {
  ::rust::String log;
  ::rust::String log_selection;
  ::rust::String text;
  // Changes when the fields or metrics the LOG view shows change
  // (`:hide-fields`, `:show-fields`), so a client can read them again.
  ::rust::String fields;
  // Changes when the LOG view's user marks change (set, toggled, or
  // cleared), so a client can read the marked messages again.
  ::rust::String marks;
  // Changes when a LOG view message's notes change (its comment,
  // tags, or annotations), so a client can read them again.
  ::rust::String notes;
  // Changes when the named searches in the LOG view or the enabled ones'
  // hits change, so a client can read them again.
  ::rust::String searches;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ViewStates

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$PollInput
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$PollInput
struct PollInput final {
  // The highest `open_requests` id the client has handled.
  ::std::size_t last_event_id CXX_DEFAULT_VALUE(0);
  ::lnav_rs_ext::ViewStates view_states;
  ::rust::Vec<::std::size_t> task_states;
  // The `log_index.seq` from the previous response.  0 asks for a reset.
  ::std::uint64_t log_index_seq CXX_DEFAULT_VALUE(0);
  // The `loading.seq` from the previous response, so the poll waits only
  // while what the bottom status bar shows hasn't changed.
  ::std::uint64_t loading_seq CXX_DEFAULT_VALUE(0);
  // Identifies an editor client, like an IDE plugin, across polls.
  ::rust::String client_id;
  // The directories, as lnav sees them, that the client can open files
  // under.  Files under them are sent to the client in `open_requests`
  // instead of being opened with an external editor command.
  ::rust::Vec<::rust::String> editor_roots;
  // Identifies the poller to lnav, filled in by the server from the
  // request, so the client can neither set it nor see it.
  ::rust::String poller_key;
  // How the poller is described to the user.
  ::rust::String poller_name;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$PollInput

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$OpenRequest
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$OpenRequest
// A file for an editor client to open.
struct OpenRequest final {
  ::std::size_t id CXX_DEFAULT_VALUE(0);
  ::rust::String path;
  ::std::uint32_t line CXX_DEFAULT_VALUE(0);
  ::std::uint32_t col CXX_DEFAULT_VALUE(0);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$OpenRequest

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexChange
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexChange
// Rows `from_row` and later of the LOG view's filtered index were added or
// replaced, leaving `row_count` rows.  An append has `from_row` equal to
// the previous row count.
struct LogIndexChange final {
  ::std::uint64_t seq CXX_DEFAULT_VALUE(0);
  ::std::uint32_t generation CXX_DEFAULT_VALUE(0);
  ::std::uint64_t from_row CXX_DEFAULT_VALUE(0);
  ::std::uint64_t row_count CXX_DEFAULT_VALUE(0);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexChange

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexState
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexState
struct LogIndexState final {
  ::std::uint64_t seq CXX_DEFAULT_VALUE(0);
  ::std::uint64_t row_count CXX_DEFAULT_VALUE(0);
  // The changes since the caller's seq aren't available (first poll, or
  // too many changes since); treat every row as changed.
  bool reset CXX_DEFAULT_VALUE(false);
  ::rust::Vec<::lnav_rs_ext::LogIndexChange> changes;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$LogIndexState

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingSubtask
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingSubtask
// Something that runs inside the `loading` task, or inside the subtask
// before it: a script that reported its progress with `:progress`, or
// lnav's own work.  Also a script's step in an `ExecError`.
struct LoadingSubtask final {
  // What it's doing.
  ::rust::String step;
  // How far it has got, out of `total`.  Equal to `total` when there's
  // no way to tell.
  ::std::uint64_t completed CXX_DEFAULT_VALUE(0);
  ::std::uint64_t total CXX_DEFAULT_VALUE(0);
  // The script's file, for a script; empty otherwise.
  ::rust::String source;
  // For lnav's own work, what it is, which says what `completed` and
  // `total` count: "sql" (the LOG view's lines while "Loading", bytes
  // while "Caching"), "files" (bytes), "write" (rows).  Empty, and left
  // out, for a script.
  ::rust::String id;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingSubtask

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingState
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingState
// What lnav is busy with: a script that reported its progress with
// `:progress`, or else what the bottom status bar's progress shows, lnav
// loading or indexing files, running SQL, caching, or writing.
struct LoadingState final {
  // lnav is busy with one of those now.
  bool active CXX_DEFAULT_VALUE(false);
  // What it's doing: the script's step, or as the bottom status bar
  // says it, "Loading", "Caching", "Writing".  Empty when it isn't busy.
  ::rust::String step;
  // How far it has got, out of `total`; for lnav's own work, the
  // percentage the bottom status bar shows.  Equal to `total` when
  // there's no way to tell.
  ::std::uint64_t completed CXX_DEFAULT_VALUE(0);
  ::std::uint64_t total CXX_DEFAULT_VALUE(0);
  // The script's file, for a script run from one; empty otherwise.
  ::rust::String source;
  // For lnav's own work, what it is, as in `LoadingSubtask`.
  ::rust::String id;
  // What runs inside it, outermost first: each runs inside the one
  // before it.
  ::rust::Vec<::lnav_rs_ext::LoadingSubtask> subtasks;
  // How much of the whole is done, as a portion from 0 to 99, counting
  // the subtasks.  It's less than 100 while lnav is busy, and doesn't go
  // back while a script's step is the same.  `NO_PORTION`, and left out,
  // when there's no way to tell.
  ::std::uint8_t portion CXX_DEFAULT_VALUE(0);
  // The `X-Lnav-Request-Id` of the external-access script lnav was
  // running when it got this far, or empty.
  ::rust::String request_id;
  // Changes when any of the other fields does.
  ::std::uint64_t seq CXX_DEFAULT_VALUE(0);

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$LoadingState

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$PollResult
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$PollResult
struct PollResult final {
  ::lnav_rs_ext::PollInput next_input;
  ::rust::Vec<::lnav_rs_ext::ExtProgress> background_tasks;
  ::lnav_rs_ext::LogIndexState log_index;
  ::rust::Vec<::lnav_rs_ext::OpenRequest> open_requests;
  ::lnav_rs_ext::LoadingState loading;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$PollResult

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecSnippet
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecSnippet
// A command that was running when a script failed or was stopped.
struct ExecSnippet final {
  // Where the command is from: the script's file, or the client's
  // address for the script it sent.
  ::rust::String source;
  // The line the command starts on, from one.
  ::std::int32_t line CXX_DEFAULT_VALUE(0);
  // The command's text.  For SQL that could not be compiled, a line
  // pointing at the problem is added.
  ::rust::String content;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecSnippet

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecError
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecError
struct ExecError final {
  // The name of the error's type, so a client can tell the errors
  // apart; see the error_type rows of the lnav_help table.
  ::rust::String error_type;
  ::rust::String msg;
  ::rust::String reason;
  ::rust::String help;
  // The steps the script, and the ones it was running, last reported
  // with `:progress`, outermost first, for showing to the user.
  ::rust::Vec<::lnav_rs_ext::LoadingSubtask> steps;
  // The command that failed or was stopped, for the script's author,
  // after the ones that ran it, outermost first.
  ::rust::Vec<::lnav_rs_ext::ExecSnippet> snippets;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecError

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecResult
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecResult
struct ExecResult final {
  // The HTTP status for an error, from the error's type.  Zero leaves
  // it to the server.
  ::std::uint16_t http_status CXX_DEFAULT_VALUE(0);
  ::rust::String status;
  ::rust::String content_type;
  ::std::int32_t content_fd CXX_DEFAULT_VALUE(0);
  ::lnav_rs_ext::ExecError error;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$ExecResult

#ifndef CXXBRIDGE1_ENUM_lnav_rs_ext$StatementChange
#define CXXBRIDGE1_ENUM_lnav_rs_ext$StatementChange
// The bits StatementChanges::statement_changes() gives for a statement.
// A message that was found to be it has to be matched again with
// `removed`; with `moved`, when the message has a source location.  A
// message found by reading it in pieces depends on the other statements
// too: it has to be matched again when nothing_removed() is false, or
// when it has a source location and nothing_moved() is false.
enum class StatementChange : ::std::uint8_t {
  // The statement was removed, or its level or category changed.
  removed = 1,
  // The statement is on other lines of its file now.
  moved = 2,
};
#endif // CXXBRIDGE1_ENUM_lnav_rs_ext$StatementChange

#ifndef CXXBRIDGE1_ENUM_lnav_rs_ext$StmtLevel
#define CXXBRIDGE1_ENUM_lnav_rs_ext$StmtLevel
// The level of a log statement or message, as far as log2src can
// tell them apart.
enum class StmtLevel : ::std::uint8_t {
  unknown = 0,
  trace = 1,
  debug = 2,
  info = 3,
  warning = 4,
  error = 5,
  fatal = 6,
};
#endif // CXXBRIDGE1_ENUM_lnav_rs_ext$StmtLevel

#ifndef CXXBRIDGE1_ENUM_lnav_rs_ext$LnavLogLevel
#define CXXBRIDGE1_ENUM_lnav_rs_ext$LnavLogLevel
enum class LnavLogLevel : ::std::uint8_t {
  trace = 0,
  debug = 1,
  info = 2,
  warning = 3,
  error = 4,
};
#endif // CXXBRIDGE1_ENUM_lnav_rs_ext$LnavLogLevel

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$StartExtResult
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$StartExtResult
struct StartExtResult final {
  ::std::uint16_t port CXX_DEFAULT_VALUE(0);
  ::rust::String error;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$StartExtResult

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceLanguageExtension
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceLanguageExtension
// A file extension log2src parses and the language it is (an LSP language id).
struct SourceLanguageExtension final {
  ::rust::String language;
  ::rust::String extension;

  using IsRelocatable = ::std::true_type;
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$SourceLanguageExtension

#ifndef CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementChanges
#define CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementChanges
// What changed in the statements since an earlier
// statements_version(), so only the messages whose match might be
// different now have to be matched again.  It can be shared by
// threads.  Waits for a source scan.
struct StatementChanges final : public ::rust::Opaque {
  // False when the changes aren't known, since it was too long ago or
  // too much changed: every message is matched again.
  bool known() const noexcept;

  // Whether no statements were added; false when the changes aren't
  // known.
  bool nothing_added() const noexcept;

  // Whether no statements were removed; false when the changes aren't
  // known.
  bool nothing_removed() const noexcept;

  // Whether no statement moved to other lines of its file, which only
  // matters to the messages with a source location, see StatementChange;
  // false when the changes aren't known.
  bool nothing_moved() const noexcept;

  // For each of `schemas`, from earlier find_log_statement_json()s,
  // the StatementChange bits for its statement.  Both bits are set
  // when the changes aren't known, or the statements were scanned
  // again since, or a schema isn't a statement's.  Takes the matcher
  // once for all of them, so they agree with each other.
  ::rust::Vec<::std::uint8_t> statement_changes(::rust::Slice<::rust::Str const> schemas) const;

  // The schema now of the statement whose schema was `schema`, when
  // the statement is the same but its ID changed, like after an edit
  // elsewhere in its file, so the messages kept for it are its now.
  // Empty when it wasn't renamed, or the changes aren't known.
  ::rust::String renamed(::rust::Str schema) const noexcept;

  // Whether a statement that was added, or for a message with a source
  // `file`, one that moved, might have logged all or part of the
  // message, so it has to be matched again: one has its key literal in
  // `body`.  Much faster than matching the message.  True
  // when the changes aren't known, or the statements were scanned again
  // since.
  bool added_match(::rust::Str file, ::std::size_t line, ::lnav_rs_ext::StmtLevel level, ::rust::Str text, ::rust::Str body, ::lnav_rs_ext::FindLogOptions const &options) const;

  ~StatementChanges() = delete;

private:
  friend ::rust::layout;
  struct layout {
    static ::std::size_t size() noexcept;
    static ::std::size_t align() noexcept;
  };
};
#endif // CXXBRIDGE1_STRUCT_lnav_rs_ext$StatementChanges

void init_ext() noexcept;

::lnav_rs_ext::CompileResult2 compile_tree(::rust::Vec<::lnav_rs_ext::SourceTreeElement> const &tree, ::lnav_rs_ext::Options const &options) noexcept;

::std::unique_ptr<::lnav_rs_ext::ExtError> add_src_root(::rust::String path) noexcept;

void discover_srcs() noexcept;

::lnav_rs_ext::ExtProgress get_status() noexcept;

// Changes only when a source scan changed the statements or the files under the
// roots; read it, not `ExtProgress::version`, to know whether to redo what comes
// from them.  Read it once the scan is no longer working.
::std::uint64_t statements_version() noexcept;

// The changes since `version`, an earlier statements_version().
// Fails if the matcher is broken.  Waits for a source scan.
::rust::Box<::lnav_rs_ext::StatementChanges> statement_changes_since(::std::uint64_t version);

// `text` is all of the message, which `body` is a part of, so a
// statement that wrote the message's header too can be found, like a
// `System.out.printf("%s:INFO:...", Instant.now())`.  Empty for a
// message whose header isn't text in front of the body, like JSON.
::std::unique_ptr<::lnav_rs_ext::FindLogResult> find_log_statement(::rust::Str file, ::std::size_t line, ::lnav_rs_ext::StmtLevel level, ::rust::Str text, ::rust::Str body) noexcept;

// What find_log_statement() gives for a message, from the `schema` of the
// statement that was already found for it, without matching it again.  Null
// in the cases where find_log_statement_by_schema_json() finds nothing;
// match the message then.
::std::unique_ptr<::lnav_rs_ext::FindLogResult> find_log_statement_by_schema(::rust::Str schema, ::rust::Str text, ::rust::Str body) noexcept;

// The statement that logged the message, with its strings copied into
// `arena`, so finding one allocates nothing on either side but the
// arena's blocks.
::lnav_rs_ext::FindLogResultJson find_log_statement_json(::rust::Str file, ::std::size_t line, ::lnav_rs_ext::StmtLevel level, ::rust::Str text, ::rust::Str body, ::lnav_rs_ext::FindLogOptions const &options, ::lnav_rs_ext::char_arena &arena) noexcept;

// Like find_log_statement_json(), but doesn't wait for a source scan, which
// holds the matcher for as long as it runs: `busy` is set and nothing is
// found when one is.
::lnav_rs_ext::FindLogResultJson try_find_log_statement_json(::rust::Str file, ::std::size_t line, ::lnav_rs_ext::StmtLevel level, ::rust::Str text, ::rust::Str body, ::lnav_rs_ext::FindLogOptions const &options, ::lnav_rs_ext::char_arena &arena, bool &busy) noexcept;

// The statement whose messages have `schema`, from an earlier
// find_log_statement_json(), and, with `options.extract_variables`, the values
// of its variables in `body`, the message it was found for: what
// find_log_statement_json() gives for the message, without matching it again.
// Nothing is found for a schema that isn't a statement's, or names none any
// more, since its file changed, or when the statement produced none of `body`;
// match the message then.  The level is always `unknown`, since whether the
// statement explains enough of the message takes the match.
::lnav_rs_ext::FindLogResultJson find_log_statement_by_schema_json(::rust::Str schema, ::rust::Str text, ::rust::Str body, ::lnav_rs_ext::FindLogOptions const &options, ::lnav_rs_ext::char_arena &arena) noexcept;

// The source details of the statement whose messages have `schema`, from
// an earlier find_log_statement_json(), copied into `arena`.  Nothing is
// found for a schema that isn't a statement's, or names none any more,
// since its file changed.
::lnav_rs_ext::StatementSrc log_statement_src(::rust::Str schema, ::lnav_rs_ext::char_arena &arena) noexcept;

// Like log_statement_src(), but doesn't wait for a source scan: `busy` is
// set and nothing is found when one runs.
::lnav_rs_ext::StatementSrc try_log_statement_src(::rust::Str schema, ::lnav_rs_ext::char_arena &arena, bool &busy) noexcept;

::rust::Vec<::lnav_rs_ext::FindLogResult> get_log_statements_for(::rust::Str file) noexcept;

// Like get_log_statements_for(), but empty with `busy` set while a source
// scan runs.
::rust::Vec<::lnav_rs_ext::FindLogResult> try_get_log_statements_for(::rust::Str file, bool &busy) noexcept;

// Find a file under the source roots, like one named in a stack trace.  The
// result is empty if the file could not be found, or with `busy` set while a
// source scan runs.
::rust::String try_find_src_file(::rust::Str path, bool &busy) noexcept;

// Like try_find_src_file(), but the path is copied into `arena`.
::string_fragment try_find_src_file_frag(::rust::Str path, ::lnav_rs_ext::char_arena &arena, bool &busy) noexcept;

::rust::Vec<::rust::String> source_languages() noexcept;

// Every extension log2src parses, whether or not the source has files with it.
::rust::Vec<::lnav_rs_ext::SourceLanguageExtension> source_language_extensions() noexcept;

// Log how the messages matched since the last call were matched, and reset the
// counters.  Nothing is logged if no messages were matched.
void log_match_stats() noexcept;

::lnav_rs_ext::StartExtResult start_ext_access(::std::uint16_t port, ::rust::String api_key) noexcept;

::rust::String set_one_time_password() noexcept;

void stop_ext_access() noexcept;
} // namespace lnav_rs_ext

#ifdef __clang__
#pragma clang diagnostic pop
#endif // __clang__
