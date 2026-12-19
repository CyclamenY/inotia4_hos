#include "bridge/jni_bridge/xml_string_store.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>

namespace inotia4::bridge::jni_bridge {
namespace {

namespace fs = std::filesystem;

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void AppendUtf8Codepoint(uint32_t cp, std::string& out) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string TrimAsciiWhitespace(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])) != 0) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])) != 0) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string DecodeXmlEntities(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '&') {
            const size_t semi = raw.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                const std::string_view ent = raw.substr(i + 1, semi - i - 1);
                if (ent == "amp") {
                    out.push_back('&');
                    i = semi + 1;
                    continue;
                }
                if (ent == "lt") {
                    out.push_back('<');
                    i = semi + 1;
                    continue;
                }
                if (ent == "gt") {
                    out.push_back('>');
                    i = semi + 1;
                    continue;
                }
                if (ent == "quot") {
                    out.push_back('"');
                    i = semi + 1;
                    continue;
                }
                if (ent == "apos") {
                    out.push_back('\'');
                    i = semi + 1;
                    continue;
                }
                if (ent.size() >= 2 && ent[0] == '#') {
                    uint32_t cp = 0;
                    bool valid = false;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        valid = ent.size() > 2;
                        for (size_t k = 2; k < ent.size() && valid; ++k) {
                            const char c = ent[k];
                            cp <<= 4;
                            if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
                            else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(c - 'A' + 10);
                            else valid = false;
                        }
                    } else {
                        valid = true;
                        for (size_t k = 1; k < ent.size() && valid; ++k) {
                            const char c = ent[k];
                            if (c >= '0' && c <= '9') cp = cp * 10 + static_cast<uint32_t>(c - '0');
                            else valid = false;
                        }
                    }
                    if (valid && cp > 0 && cp <= 0x10FFFF) {
                        AppendUtf8Codepoint(cp, out);
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out.push_back(raw[i]);
        ++i;
    }
    return out;
}

// Shared plist builder receiving normalized SAX-like events from both AXML and text XML parsers.
class PlistBuilder {
public:
    explicit PlistBuilder(std::unordered_map<std::string, std::vector<std::string>>& target)
        : target_(target) {}

    void OnStartTag(std::string_view tag) {
        if (tag == "key") {
            inKey_ = true;
            textAccum_.clear();
        } else if (tag == "array") {
            inArray_ = true;
            arrayValues_.clear();
        } else if (tag == "string") {
            inString_ = true;
            textAccum_.clear();
        }
    }

    void OnText(std::string_view text) {
        if (inKey_ || inString_) {
            textAccum_.append(text);
        }
    }

    void OnEndTag(std::string_view tag) {
        if (tag == "key" && inKey_) {
            currentKey_ = TrimAsciiWhitespace(textAccum_);
            inKey_ = false;
            textAccum_.clear();
        } else if (tag == "string" && inString_) {
            if (!currentKey_.empty()) {
                if (inArray_) {
                    arrayValues_.push_back(textAccum_);
                } else {
                    target_[currentKey_] = {textAccum_};
                    currentKey_.clear();
                }
            }
            inString_ = false;
            textAccum_.clear();
        } else if (tag == "array" && inArray_) {
            if (!currentKey_.empty()) {
                target_[currentKey_] = std::move(arrayValues_);
                currentKey_.clear();
            }
            arrayValues_.clear();
            inArray_ = false;
        } else if (!inArray_ && (tag == "integer" || tag == "real" || tag == "true" ||
                                 tag == "false" || tag == "date" || tag == "data" ||
                                 tag == "dict")) {
            currentKey_.clear();
        }
    }

private:
    std::unordered_map<std::string, std::vector<std::string>>& target_;
    bool inKey_ = false;
    bool inArray_ = false;
    bool inString_ = false;
    std::string currentKey_;
    std::string textAccum_;
    std::vector<std::string> arrayValues_;
};

bool ParseAxmlStringPool(
    const uint8_t* chunk,
    size_t chunkSize,
    std::vector<std::string>* outStrings) {
    if (chunkSize < 28) {
        return false;
    }
    const uint32_t stringCount = ReadLe32(chunk + 8);
    const uint32_t flags = ReadLe32(chunk + 16);
    const uint32_t stringsStart = ReadLe32(chunk + 20);
    const bool isUtf8 = (flags & (1u << 8)) != 0;

    if (stringCount > 100000u || stringsStart > chunkSize ||
        28u + static_cast<size_t>(stringCount) * 4u > chunkSize) {
        return false;
    }

    outStrings->clear();
    outStrings->reserve(stringCount);

    for (uint32_t i = 0; i < stringCount; ++i) {
        const uint32_t off = ReadLe32(chunk + 28 + static_cast<size_t>(i) * 4u);
        size_t pos = static_cast<size_t>(stringsStart) + static_cast<size_t>(off);
        if (pos >= chunkSize) {
            return false;
        }
        if (isUtf8) {
            // UTF-8 pool entry: utf16_len (1-2B), utf8_len (1-2B), utf8 bytes, NUL.
            const uint8_t l1 = chunk[pos++];
            if ((l1 & 0x80u) != 0) {
                if (pos >= chunkSize) return false;
                ++pos;
            }
            if (pos >= chunkSize) return false;
            uint32_t byteLen = chunk[pos++];
            if ((byteLen & 0x80u) != 0) {
                if (pos >= chunkSize) return false;
                byteLen = ((byteLen & 0x7Fu) << 8) | chunk[pos++];
            }
            if (pos + byteLen > chunkSize) return false;
            outStrings->emplace_back(reinterpret_cast<const char*>(chunk + pos), byteLen);
        } else {
            if (pos + 2 > chunkSize) return false;
            uint32_t charLen = ReadLe16(chunk + pos);
            pos += 2;
            if ((charLen & 0x8000u) != 0) {
                if (pos + 2 > chunkSize) return false;
                charLen = ((charLen & 0x7FFFu) << 16) | ReadLe16(chunk + pos);
                pos += 2;
            }
            if (pos + static_cast<size_t>(charLen) * 2u > chunkSize) return false;
            std::string utf8;
            utf8.reserve(charLen);
            for (uint32_t j = 0; j < charLen; ++j) {
                uint32_t cp = ReadLe16(chunk + pos + static_cast<size_t>(j) * 2u);
                if (cp >= 0xD800u && cp <= 0xDBFFu && j + 1 < charLen) {
                    const uint32_t low = ReadLe16(chunk + pos + static_cast<size_t>(j + 1) * 2u);
                    if (low >= 0xDC00u && low <= 0xDFFFu) {
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                        ++j;
                    }
                }
                AppendUtf8Codepoint(cp, utf8);
            }
            outStrings->push_back(std::move(utf8));
        }
    }
    return true;
}

bool ParseBinaryAxmlPlist(
    const uint8_t* data,
    size_t size,
    std::unordered_map<std::string, std::vector<std::string>>* outMap) {
    if (size < 8 || ReadLe16(data) != 0x0003u) {
        return false;
    }
    const uint16_t rootHeaderSize = ReadLe16(data + 2);
    const uint32_t totalSize = ReadLe32(data + 4);
    if (rootHeaderSize < 8 || rootHeaderSize > size) {
        return false;
    }
    const size_t limit = std::min<size_t>(size, totalSize);

    std::vector<std::string> strings;
    PlistBuilder builder(*outMap);
    size_t pos = rootHeaderSize;
    while (pos + 8 <= limit) {
        const uint16_t chunkType = ReadLe16(data + pos);
        const uint32_t chunkSize = ReadLe32(data + pos + 4);
        if (chunkSize < 8 || pos + chunkSize > limit) {
            break;
        }
        const uint8_t* chunk = data + pos;
        if (chunkType == 0x0001u) { // RES_STRING_POOL_TYPE
            if (!ParseAxmlStringPool(chunk, chunkSize, &strings)) {
                return false;
            }
        } else if (chunkType == 0x0102u && chunkSize >= 24) { // RES_XML_START_ELEMENT_TYPE
            const uint32_t nameIdx = ReadLe32(chunk + 20);
            if (nameIdx < strings.size()) {
                builder.OnStartTag(strings[nameIdx]);
            }
        } else if (chunkType == 0x0103u && chunkSize >= 24) { // RES_XML_END_ELEMENT_TYPE
            const uint32_t nameIdx = ReadLe32(chunk + 20);
            if (nameIdx < strings.size()) {
                builder.OnEndTag(strings[nameIdx]);
            }
        } else if (chunkType == 0x0104u && chunkSize >= 20) { // RES_XML_CDATA_TYPE
            const uint32_t textIdx = ReadLe32(chunk + 16);
            if (textIdx < strings.size()) {
                builder.OnText(strings[textIdx]);
            }
        }
        pos += chunkSize;
    }
    return !strings.empty();
}

bool ParseTextPlist(
    const uint8_t* data,
    size_t size,
    std::unordered_map<std::string, std::vector<std::string>>* outMap) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    PlistBuilder builder(*outMap);
    size_t pos = 0;
    bool parsedAnyTag = false;
    while (pos < text.size()) {
        const size_t lt = text.find('<', pos);
        if (lt == std::string_view::npos) {
            if (pos < text.size()) {
                builder.OnText(DecodeXmlEntities(text.substr(pos)));
            }
            break;
        }
        if (lt > pos) {
            builder.OnText(DecodeXmlEntities(text.substr(pos, lt - pos)));
        }
        if (text.compare(lt, 4, "<!--") == 0) {
            const size_t commentEnd = text.find("-->", lt + 4);
            if (commentEnd == std::string_view::npos) break;
            pos = commentEnd + 3;
            continue;
        }
        if (text.compare(lt, 9, "<![CDATA[") == 0) {
            const size_t cdataEnd = text.find("]]>", lt + 9);
            if (cdataEnd == std::string_view::npos) break;
            builder.OnText(text.substr(lt + 9, cdataEnd - (lt + 9)));
            pos = cdataEnd + 3;
            continue;
        }
        const size_t gt = text.find('>', lt + 1);
        if (gt == std::string_view::npos) {
            break;
        }
        const std::string_view inner = text.substr(lt + 1, gt - lt - 1);
        if (!inner.empty() && inner[0] != '?' && inner[0] != '!') {
            parsedAnyTag = true;
            const bool isClose = inner[0] == '/';
            const bool isSelfClosing = !isClose && inner.back() == '/';
            size_t nameStart = isClose ? 1 : 0;
            while (nameStart < inner.size() &&
                   std::isspace(static_cast<unsigned char>(inner[nameStart])) != 0) {
                ++nameStart;
            }
            size_t nameEnd = nameStart;
            while (nameEnd < inner.size() &&
                   std::isspace(static_cast<unsigned char>(inner[nameEnd])) == 0 &&
                   inner[nameEnd] != '/') {
                ++nameEnd;
            }
            const std::string_view tagName = inner.substr(nameStart, nameEnd - nameStart);
            if (isClose) {
                builder.OnEndTag(tagName);
            } else {
                builder.OnStartTag(tagName);
                if (isSelfClosing) {
                    builder.OnEndTag(tagName);
                }
            }
        }
        pos = gt + 1;
    }
    return parsedAnyTag;
}

std::string NormalizeXmlBaseName(std::string_view xmlName) {
    if (xmlName.empty() || xmlName.find("..") != std::string_view::npos ||
        xmlName.find('/') != std::string_view::npos ||
        xmlName.find('\\') != std::string_view::npos) {
        return {};
    }
    std::string name(xmlName);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".xml") == 0) {
        name.resize(name.size() - 4);
    }
    return name;
}

} // namespace

XmlStringStore::XmlStringStore(std::vector<std::string> searchDirs)
    : searchDirs_(std::move(searchDirs)) {}

bool XmlStringStore::ParsePlistBytes(const uint8_t* data, size_t size, PlistMap* outMap) {
    if (data == nullptr || size == 0 || outMap == nullptr) {
        return false;
    }
    outMap->clear();
    if (size >= 8 && ReadLe16(data) == 0x0003u) {
        return ParseBinaryAxmlPlist(data, size, outMap);
    }
    return ParseTextPlist(data, size, outMap);
}

bool XmlStringStore::LoadFromBytes(std::string_view xmlName, const uint8_t* data, size_t size) {
    const std::string normName = NormalizeXmlBaseName(xmlName);
    if (normName.empty()) {
        return false;
    }
    PlistMap parsed;
    if (!ParsePlistBytes(data, size, &parsed)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    cache_[normName] = std::move(parsed);
    return true;
}

bool XmlStringStore::EnsureLoadedLocked(std::string_view xmlName) const {
    const std::string normName = NormalizeXmlBaseName(xmlName);
    if (normName.empty()) {
        return false;
    }
    if (cache_.find(normName) != cache_.end()) {
        return true;
    }
    const std::string fileName = normName + ".xml";
    for (const std::string& dir : searchDirs_) {
        if (dir.empty()) {
            continue;
        }
        const fs::path candidate = fs::path(dir) / fileName;
        std::error_code ec;
        if (!fs::is_regular_file(candidate, ec)) {
            continue;
        }
        std::ifstream ifs(candidate, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) {
            continue;
        }
        const std::streamsize fsize = ifs.tellg();
        if (fsize <= 0 || fsize > 4 * 1024 * 1024) {
            continue;
        }
        ifs.seekg(0, std::ios::beg);
        std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
        if (!ifs.read(reinterpret_cast<char*>(bytes.data()), fsize)) {
            continue;
        }
        PlistMap parsed;
        if (ParsePlistBytes(bytes.data(), bytes.size(), &parsed)) {
            cache_.emplace(normName, std::move(parsed));
            return true;
        }
    }
    // Negative-cache missing/unparseable XMLs to avoid repeated sandbox disk probes.
    cache_.emplace(normName, PlistMap{});
    return false;
}

std::optional<std::string> XmlStringStore::Lookup(
    std::string_view xmlName,
    std::string_view key,
    int32_t langIndex) const {
    const std::string normName = NormalizeXmlBaseName(xmlName);
    if (normName.empty() || key.empty()) {
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!EnsureLoadedLocked(normName)) {
        return std::nullopt;
    }
    const auto fileIt = cache_.find(normName);
    if (fileIt == cache_.end()) {
        return std::nullopt;
    }
    const auto keyIt = fileIt->second.find(std::string(key));
    if (keyIt == fileIt->second.end() || keyIt->second.empty()) {
        return std::nullopt;
    }
    const auto& values = keyIt->second;
    if (langIndex >= 0 && static_cast<size_t>(langIndex) < values.size()) {
        return values[static_cast<size_t>(langIndex)];
    }
    return values[0];
}

} // namespace inotia4::bridge::jni_bridge
