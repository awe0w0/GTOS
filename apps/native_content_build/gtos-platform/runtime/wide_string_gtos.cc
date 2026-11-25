#include <wchar.h>
#include <wctype.h>

namespace {
int CompareWide(wchar_t left, wchar_t right) {
  return left < right ? -1 : left > right ? 1 : 0;
}
}  // namespace

// These C entry points take bounds or terminated strings from their callers.
#if defined(__clang__)
#pragma clang unsafe_buffer_usage begin
#endif
extern "C" int wmemcmp(const wchar_t* left, const wchar_t* right,
                      size_t count) noexcept {
  for (size_t i = 0; i < count; ++i) {
    if (const int order = CompareWide(left[i], right[i]))
      return order;
  }
  return 0;
}

extern "C" int wcsncmp(const wchar_t* left, const wchar_t* right,
                      size_t count) noexcept {
  for (size_t i = 0; i < count; ++i) {
    if (const int order = CompareWide(left[i], right[i]))
      return order;
    if (left[i] == L'\0')
      break;
  }
  return 0;
}

extern "C" int wcscmp(const wchar_t* left, const wchar_t* right) noexcept {
  return wcsncmp(left, right, static_cast<size_t>(-1));
}

extern "C" wchar_t* wcscpy(wchar_t* destination,
                           const wchar_t* source) noexcept {
  wchar_t* next = destination;
  while ((*next++ = *source++) != L'\0') {
  }
  return destination;
}

extern "C" const wchar_t* wcspbrk(const wchar_t* text,
                                  const wchar_t* members) noexcept {
  for (; *text != L'\0'; ++text) {
    for (const wchar_t* candidate = members; *candidate != L'\0'; ++candidate) {
      if (*text == *candidate)
        return text;
    }
  }
  return nullptr;
}
#if defined(__clang__)
#pragma clang unsafe_buffer_usage end
#endif

// Case conversion for the SDK's C locale.
extern "C" wint_t towupper(wint_t value) noexcept {
  return value >= L'a' && value <= L'z' ? value - L'a' + L'A' : value;
}

extern "C" wint_t towlower(wint_t value) noexcept {
  return value >= L'A' && value <= L'Z' ? value - L'A' + L'a' : value;
}
