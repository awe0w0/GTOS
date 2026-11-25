// Copyright 2026 The Chromium Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#include "src/__support/arg_list.h"
#include "src/__support/printf_core/converter.h"
#include "src/__support/printf_core/parser.h"
#include "src/__support/printf_core/writer.h"
#include "src/__support/wchar/mbsnrtowcs.h"
#include "src/__support/wchar/wcsnrtombs.h"

namespace {
namespace libc = LIBC_NAMESPACE;
namespace printf_lib = libc::printf_core;
using WideSection = printf_lib::BasicFormatSection<wchar_t>;
using WideWriter = decltype(printf_lib::make_drop_overflow_writer(
    static_cast<wchar_t*>(nullptr), 0));

int WriteAscii(libc::cpp::string_view text, void* state) {
  auto& output = *static_cast<WideWriter*>(state);
  if (text.size() > output.get_write_buffer().buff_len -
                        output.get_write_buffer().buff_cur)
    return -EOVERFLOW;
  for (unsigned char ch : text)
    output.write(static_cast<wchar_t>(ch));
  return printf_lib::WRITE_OK;
}

int WriteNumeric(WideWriter& output, const WideSection& section) {
  printf_lib::FormatSection narrow{};
  narrow.has_conv = true;
  narrow.flags = section.flags;
  narrow.length_modifier = section.length_modifier;
  narrow.bit_width = section.bit_width;
  narrow.min_width = section.min_width;
  narrow.precision = section.precision;
  narrow.conv_name = static_cast<char>(section.conv_name);
  if (section.conv_name == L'p')
    narrow.conv_val_ptr = section.conv_val_ptr;
  else
    narrow.conv_val_raw = section.conv_val_raw;

  char bytes[64];
  auto writer = printf_lib::make_writer(
      bytes, sizeof(bytes),
      printf_lib::overflow_write_flush_to_sink<char, WriteAscii>, &output);
  const int result = printf_lib::convert(&writer, narrow);
  if (result < 0)
    return -result;
  return -writer.get_write_buffer().flush_to_sink<WriteAscii>(&output);
}

void Pad(WideWriter& output, const WideSection& section, size_t length,
         bool after) {
  const bool left = section.flags & printf_lib::LEFT_JUSTIFIED;
  if (left == after && section.min_width > 0 &&
      static_cast<size_t>(section.min_width) > length)
    output.write(L' ', static_cast<size_t>(section.min_width) - length);
}

int WriteText(WideWriter& output, const WideSection& section) {
  if (section.conv_name == L'c') {
    const auto value = static_cast<uint32_t>(section.conv_val_raw);
    const bool wide = section.length_modifier == printf_lib::LengthModifier::l;
    const uint32_t code = wide ? value : static_cast<unsigned char>(value);
    if ((wide && (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))) ||
        (!wide && code > 0x7f))
      return EILSEQ;
    Pad(output, section, 1, false);
    output.write(static_cast<wchar_t>(code));
    Pad(output, section, 1, true);
    return 0;
  }

  const size_t available = output.get_write_buffer().buff_len -
                           output.get_write_buffer().buff_cur;
  size_t limit = available + 1;
  if (section.precision >= 0 && static_cast<size_t>(section.precision) < limit)
    limit = static_cast<size_t>(section.precision);
  if (!section.conv_val_ptr ||
      section.length_modifier == printf_lib::LengthModifier::l) {
    const wchar_t* text = section.conv_val_ptr
                              ? static_cast<const wchar_t*>(section.conv_val_ptr)
                              : L"(null)";
    size_t size = 0;
    while (size < limit && text[size])
      ++size;
    if (size > available)
      return EOVERFLOW;
    Pad(output, section, size, false);
    output.write({text, size});
    Pad(output, section, size, true);
    return 0;
  }

  const auto* text = static_cast<const char8_t*>(section.conv_val_ptr);
  libc::internal::mbstate state{};
  libc::internal::StringConverter<char8_t> length(text, &state, limit);
  size_t size = 0;
  auto ch = length.pop<char32_t>();
  while (ch.has_value() && ch.value()) {
    ++size;
    ch = length.pop<char32_t>();
  }
  if (!ch.has_value() && ch.error() != -1)
    return EILSEQ;
  if (size > available)
    return EOVERFLOW;

  Pad(output, section, size, false);
  libc::internal::mbstate next_state{};
  libc::internal::StringConverter<char8_t> decoded(text, &next_state, size);
  for (size_t i = 0; i < size; ++i) {
    ch = decoded.pop<char32_t>();
    if (!ch.has_value())
      return EILSEQ;
    output.write(static_cast<wchar_t>(ch.value()));
  }
  Pad(output, section, size, true);
  return 0;
}
}  // namespace

extern "C" int gtos_pdf_vswprintf(wchar_t* buffer, size_t capacity,
                                 const wchar_t* format, va_list values) {
  if (!capacity || capacity > INT_MAX) {
    errno = EOVERFLOW;
    return -1;
  }
  auto writer = printf_lib::make_drop_overflow_writer(buffer, capacity - 1);
  libc::internal::ArgList args(values);
  printf_lib::Parser<libc::internal::ArgList, wchar_t> parser(format, args);
  for (auto section = parser.get_next_section(); !section.raw_string.empty();
       section = parser.get_next_section()) {
    int error = 0;
    if (section.min_width > 0 && static_cast<size_t>(section.min_width) >=
                                    capacity - writer.get_chars_written())
      error = EOVERFLOW;
    else if (!section.has_conv)
      writer.write(section.raw_string);
    else if (section.conv_name == L'%')
      writer.write(L'%');
    else if (section.conv_name == L'c' || section.conv_name == L's')
      error = WriteText(writer, section);
    else if (section.conv_name > 0 && section.conv_name <= 127 &&
             strchr("diuoxXbBfFeEgGaAp", static_cast<char>(section.conv_name)))
      error = WriteNumeric(writer, section);
    else
      error = EINVAL;

    if (error || writer.get_chars_written() >= capacity) {
      buffer[writer.get_write_buffer().buff_cur] = L'\0';
      errno = error ? error : EOVERFLOW;
      return -1;
    }
  }
  buffer[writer.get_write_buffer().buff_cur] = L'\0';
  return static_cast<int>(writer.get_chars_written());
}

extern "C" size_t gtos_pdf_wcsftime(wchar_t* buffer, size_t capacity,
                                  const wchar_t* format, const tm* time) {
  if (!capacity || capacity > SIZE_MAX / 4)
    return 0;
  const wchar_t* input = format;
  libc::internal::mbstate state{};
  const auto size =
      libc::internal::wcsnrtombs(nullptr, &input, SIZE_MAX, 0, &state);
  if (!size.has_value() || size.value() == SIZE_MAX)
    return 0;
  auto* utf8_format = static_cast<char*>(malloc(size.value() + 1));
  if (!utf8_format)
    return 0;
  state = {};
  const auto encoded = libc::internal::wcsnrtombs(
      utf8_format, &input, SIZE_MAX, size.value() + 1, &state);
  if (!encoded.has_value() || input) {
    free(utf8_format);
    return 0;
  }
  auto* utf8_output = static_cast<char*>(malloc(capacity * 4));
  if (!utf8_output) {
    free(utf8_format);
    return 0;
  }
  const size_t written = strftime(utf8_output, capacity * 4, utf8_format, time);
  free(utf8_format);
  if (!written) {
    free(utf8_output);
    buffer[0] = L'\0';
    return 0;
  }
  const char* bytes = utf8_output;
  state = {};
  const auto converted = libc::internal::mbsnrtowcs(
      buffer, &bytes, written + 1, capacity, &state);
  const bool complete = converted.has_value() && !bytes;
  free(utf8_output);
  if (!complete) {
    buffer[0] = L'\0';
    return 0;
  }
  return converted.value();
}
