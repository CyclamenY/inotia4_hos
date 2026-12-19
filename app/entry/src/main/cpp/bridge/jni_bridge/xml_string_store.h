#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_XML_STRING_STORE_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_XML_STRING_STORE_H_

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace inotia4::bridge::jni_bridge {

// Thread-safe lookup store for Android plist XML resources (`res/xml/<name>.xml`)
// backing WrapperUserDefined.GetStringFromXml / GetStringFromXmlEx.
// Supports both compiled Android Binary XML (AXML) and plain-text XML plists.
class XmlStringStore {
public:
    explicit XmlStringStore(std::vector<std::string> searchDirs = {});

    // Parses raw bytes (AXML or UTF-8 text plist) and caches under `xmlName`.
    bool LoadFromBytes(std::string_view xmlName, const uint8_t* data, size_t size);

    // Looks up `key` inside `xmlName` at `langIndex` (falling back to index 0 when
    // `langIndex` is out of bounds for an array, matching WrapperUserDefined.GetStringFromXmlEx).
    // Loads `<dir>/<xmlName>.xml` lazily from `searchDirs` if not already cached.
    std::optional<std::string> Lookup(
        std::string_view xmlName,
        std::string_view key,
        int32_t langIndex = 0) const;

private:
    using PlistMap = std::unordered_map<std::string, std::vector<std::string>>;

    bool EnsureLoadedLocked(std::string_view xmlName) const;
    static bool ParsePlistBytes(const uint8_t* data, size_t size, PlistMap* outMap);

    std::vector<std::string> searchDirs_;
    mutable std::mutex mutex_;
    mutable std::unordered_map<std::string, PlistMap> cache_;
};

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_XML_STRING_STORE_H_
