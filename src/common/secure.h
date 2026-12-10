#pragma once
// Zero-on-free containers for anything secret (passwords, decrypted blobs, wire payloads).
// NOTE: std::wstring is deliberately NOT used for secrets: small-string optimisation keeps
// short strings inline and they would never be wiped on destruction.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace howdy {

inline void secure_zero(void* p, size_t n) {
#ifdef _WIN32
  SecureZeroMemory(p, n);
#else
  volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
  while (n--) *v++ = 0;
#endif
}

template <class T>
struct ZeroAllocator {
  using value_type = T;
  ZeroAllocator() = default;
  template <class U>
  ZeroAllocator(const ZeroAllocator<U>&) {}
  T* allocate(size_t n) { return std::allocator<T>().allocate(n); }
  void deallocate(T* p, size_t n) {
    secure_zero(p, n * sizeof(T));
    std::allocator<T>().deallocate(p, n);
  }
  template <class U>
  bool operator==(const ZeroAllocator<U>&) const { return true; }
  template <class U>
  bool operator!=(const ZeroAllocator<U>&) const { return false; }
};

using SecureBytes = std::vector<uint8_t, ZeroAllocator<uint8_t>>;

// Always NUL terminated; wiped on destruction / wipe().
class SecureWString {
 public:
  SecureWString() { v_.push_back(0); }
  SecureWString(const SecureWString&) = default;
  SecureWString& operator=(const SecureWString&) = default;
  ~SecureWString() { wipe(); }
  void assign(const wchar_t* p, size_t n) {
    wipe();
    v_.assign(p, p + n);
    v_.push_back(0);
  }
  const wchar_t* c_str() const { return v_.data(); }
  const wchar_t* data() const { return v_.data(); }
  size_t size() const { return v_.size() - 1; }
  bool empty() const { return size() == 0; }
  void wipe() {
    if (!v_.empty()) secure_zero(v_.data(), v_.size() * sizeof(wchar_t));
    v_.clear();
    v_.push_back(0);
  }

 private:
  std::vector<wchar_t, ZeroAllocator<wchar_t>> v_;
};

}  // namespace howdy
