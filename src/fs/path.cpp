#include "fs/files.hpp"
#include <string.h>

namespace os {
static bool separator(char x) { return x == '\\' || x == '/'; }

// Count UTF-16 units without accepting overlong forms, surrogates or truncated UTF-8.
static Error component(const char* s, size_t len) {
    if (!len || s[len-1] == ' ' || s[len-1] == '.') return Error::invalid;
    unsigned units = 0;
    for (size_t i = 0; i < len;) {
        unsigned c = (unsigned char)s[i++];
        if (c < 32 || (c < 128 && strchr(":*?\"<>|", c))) return Error::invalid;
        if (c >= 128) {
            if (c < 0xc2 || c > 0xf4) return Error::invalid;
            unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            unsigned cp = c & (0x3f >> n);
            if (n > len - i) return Error::invalid;
            for (unsigned j = 0; j < n; ++j) {
                unsigned b = (unsigned char)s[i++];
                if ((b & 0xc0) != 0x80) return Error::invalid;
                cp = (cp << 6) | (b & 63);
            }
            if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
                (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
                return Error::invalid;
            if (cp >= 0x10000) ++units;
        }
        if (++units > 255) return Error::tooLong;
    }
    return Error::ok;
}

Error Path::parse(const char* s, Path& out) {
    if (!s || !s[0] || s[1] != ':' || !separator(s[2])) return Error::invalid;
    char d = s[0];
    if (d >= 'a' && d <= 'z') d -= 'a' - 'A';
    if (d < 'A' || d > 'Z') return Error::invalid;
    Path tmp;
    tmp.value_[0] = d;
    tmp.value_[1] = ':';
    tmp.value_[2] = '\\';
    Error e = tmp.append(s+3);
    if (e == Error::ok) out = tmp;
    return e;
}

Error Path::child(const char* relative, Path& out) const {
    if (!drive() || !relative || !*relative || separator(*relative)) return Error::invalid;
    Path tmp = *this;
    Error e = tmp.append(relative);
    if (e == Error::ok) out = tmp;
    return e;
}

Error Path::append(const char* s) {
    size_t end = strlen(value_);
    while (*s) {
        if (separator(*s)) { ++s; continue; }
        const char* start = s;
        while (*s && !separator(*s)) ++s;
        size_t len = s - start;
        if (len == 1 && *start == '.') continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (end == 3) return Error::aboveRoot;
            while (end > 3 && value_[end-1] != '\\') --end;
            if (end > 3) --end;
        } else {
            Error e = component(start, len);
            if (e != Error::ok) return e;
            if (len + (end > 3) >= PathCapacity - end) return Error::tooLong;
            if (end > 3) value_[end++] = '\\';
            memcpy(value_ + end, start, len);
            end += len;
        }
        value_[end] = 0;
    }
    return Error::ok;
}

const char* Path::name() const {
    const char* last = value_;
    for (const char* p = value_; *p; ++p) if (*p == '\\') last = p + 1;
    return last;
}
}
