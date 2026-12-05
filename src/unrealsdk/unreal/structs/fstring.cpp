#include "unrealsdk/pch.h"

#include "unrealsdk/unreal/structs/fstring.h"
#include "unrealsdk/unreal/structs/tarray.h"
#include "unrealsdk/unreal/structs/tarray_funcs.h"
#include "unrealsdk/unrealsdk.h"
#include "unrealsdk/utils.h"

namespace unrealsdk::unreal {

namespace {

using size_type = decltype(TArray<wchar_t>::count);

/**
 * @brief Gets the size of an stl string, ensuring it's valid to fit into a TArray.
 *
 * @param str The string to get the size of.
 * @return The size of the string.
 */
size_type valid_size(std::wstring_view str) {
    const size_t size = str.size() + 1;  // Include the null terminator
    if (size > static_cast<size_t>(std::numeric_limits<size_type>::max())) {
        throw std::length_error("Tried to allocate a string longer than TArray max capacity!");
    }
    return static_cast<size_type>(size);
}

}  // namespace

#pragma region TemporaryFString

TemporaryFString::TemporaryFString(std::wstring_view str)
    : TArray{.data = str.data(), .count = valid_size(str), .max = valid_size(str)} {}

#pragma endregion

#pragma region UnmanagedFString

UnmanagedFString::UnmanagedFString(decltype(data) data, decltype(count) count, decltype(max) max)
    : TArray{.data = data, .count = count, .max = max} {}
UnmanagedFString::UnmanagedFString(std::string_view str)
    : UnmanagedFString(unrealsdk::utils::widen(str)) {}
UnmanagedFString::UnmanagedFString(std::wstring_view str)
    : TArray{.data = nullptr, .count = 0, .max = 0} {
    if (!str.empty()) {
        const auto size = valid_size(str);
        this->resize(size);
        memcpy(this->data, str.data(), size * sizeof(*this->data));
    }
}
UnmanagedFString::UnmanagedFString(UnmanagedFString&& other) noexcept
    : TArray{
          .data = std::exchange(other.data, nullptr),
          .count = std::exchange(other.count, 0),
          .max = std::exchange(other.max, 0),
      } {}

UnmanagedFString& UnmanagedFString::operator=(std::string_view str) {
    return *this = UnmanagedFString{str};
}
UnmanagedFString& UnmanagedFString::operator=(std::wstring_view str) {
    return *this = UnmanagedFString{str};
}
UnmanagedFString& UnmanagedFString::operator=(UnmanagedFString&& other) noexcept {
    std::swap(this->data, other.data);
    std::swap(this->count, other.count);
    std::swap(this->max, other.max);
    return *this;
}

UnmanagedFString::operator std::string() const {
    return unrealsdk::utils::narrow(this->operator std::wstring_view());
}
UnmanagedFString::operator std::wstring() const {
    return std::wstring{this->operator std::wstring_view()};
}
UnmanagedFString::operator std::wstring_view() const {
    // You'd think data == nullptr implies size == 0, but occasionally during game shutdown I've
    // seen otherwise.
    auto size = this->size();
    if (size == 0 || this->data == nullptr) {
        return L"";
    }

    // Remove a single trailing null, if necessary
    if (this->data[size - 1] == L'\0') {
        size--;
    }

    return {this->data, size};
}

#pragma endregion

#pragma region ManagedFString

ManagedFString::~ManagedFString() {
    this->free();
}

ManagedFString::ManagedFString(const UnmanagedFString& other)
    : UnmanagedFString{unrealsdk::u_malloc<wchar_t>(other.max), other.count, other.max} {
    memcpy(this->data, other.data, this->count * sizeof(*this->data));
}

ManagedFString& ManagedFString::operator=(const UnmanagedFString& other) {
    this->resize(other.count);
    memcpy(this->data, other.data, this->count * sizeof(*this->data));
    return *this;
}

#pragma endregion

}  // namespace unrealsdk::unreal
