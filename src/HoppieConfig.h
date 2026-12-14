#pragma once

#include <cstddef>
#include <string>

namespace yal {

constexpr std::size_t kMaxPrefsBytes = 1024 * 1024;

enum class Network { Hoppie, SayIntentions };
const char* NetworkName(Network network);
bool ValidSiKey(const std::string& key);

struct ProviderConfig {
    bool selected = false;
    bool valid = true;
    Network network = Network::Hoppie;
    std::string hoppieKey;
    std::string siKey;
    std::string error;
    bool modern = false;

    // Returns the selected provider's key, never the other provider's key.
    // Callers must also require selected && valid before dispatching.
    std::string ActiveKey() const;
};

ProviderConfig ParseProviderPrefs(const std::string& fullContents);

enum class FileKind { Absent, Regular, Invalid };
struct FileRead {
    FileKind kind = FileKind::Invalid;
    std::string text;
    std::string error;
};

// Paths are UTF-8. Reads follow regular-file symlinks, never nonregular files.
// Invalid/oversized/incomplete reads return no partial text. Diagnostics never
// contain paths, input values or credentials.
FileRead ReadPrefsFile(const std::string& path);

namespace testing {
// Uses the real reader; invokes the hook once after the first nonempty chunk,
// on the reading thread. No global hook or production-path callback is retained.
// Windows file I/O is serialized; hooks must not re-enter the file I/O API.
FileRead ReadPrefsFileWithFirstChunkHook(const std::string& path,
                                       void (*afterFirstChunk)(void*), void* context);
}  // namespace testing

// Same-directory atomic replacement. Rejects symlink/nonregular target leaves
// and ANY existing <path>.tmp staging leaf, without modifying either. New and
// replacement files are owner-only (POSIX 0600; Windows protected user DACL).
// Parent directories must already exist and be trusted. Does not promise
// directory-entry durability across a power failure. Windows needs Advapi32.
// Windows readers/writers in this module serialize; external locks may fail.
bool WritePrefsAtomic(const std::string& path, const std::string& text,
                      std::string* error);

// Explicit-save migration only: replace all provider/key fields with canonical
// fields, preserving other lines verbatim. Inputs must round-trip unchanged;
// SI keys are not trimmed/unquoted. Any nonempty SI key must be valid, even if
// inactive. Empty active keys MAY be saved to persist a blocked configuration;
// ParseProviderPrefs then returns selected=true, valid=false. Throws
// std::invalid_argument for invalid arguments/content or a size-limit breach.
std::string SerializeProviderPrefs(const std::string& existing, Network network,
                                  const std::string& hoppieKey,
                                  const std::string& siKey);

}  // namespace yal
