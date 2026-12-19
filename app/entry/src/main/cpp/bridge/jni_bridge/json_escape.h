#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_JSON_ESCAPE_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_JSON_ESCAPE_H_

#include <cstdio>
#include <sstream>
#include <string_view>

namespace inotia4::bridge::jni_bridge {

inline void AppendJsonEscaped(std::ostringstream& oss, std::string_view text) {
    for (unsigned char ch : text) {
        switch (ch) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    oss << buf;
                } else {
                    oss << static_cast<char>(ch);
                }
                break;
        }
    }
}

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_JSON_ESCAPE_H_
