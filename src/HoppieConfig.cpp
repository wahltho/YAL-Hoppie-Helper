#include "HoppieConfig.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#endif
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/acl.h>
#endif
#endif

namespace yal {
namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
// Win32 replacement may conflict with even short-lived metadata read handles.
// Serialize this module's readers/writers; external locks still fail closed.
std::mutex gPrefsFileMutex;
#endif

bool Space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\v' || c == '\f';
}

std::string Trim(const std::string& text) {
    std::size_t first = 0;
    std::size_t end = text.size();
    while (first < end && Space(static_cast<unsigned char>(text[first]))) ++first;
    while (end > first && Space(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(first, end - first);
}

std::string Lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

std::string LegacyValue(const std::string& text) {
    std::string value = Trim(text);
    if (value.size() >= 2 &&
        ((value.front() == '"' && value.back() == '"') ||
         (value.front() == '\'' && value.back() == '\''))) {
        value = value.substr(1, value.size() - 2);
    }
    return Trim(value);
}

bool HasLineControl(const std::string& text) {
    return text.find_first_of(std::string("\0\r\n", 3)) != std::string::npos;
}

// Keep the existing legacy numeric-prefix acceptance for source selection.
// This module does not interpret or change debug levels/poll settings.
bool LegacyNumber(const std::string& text) {
    char* end = nullptr;
    std::strtol(text.c_str(), &end, 10);
    return end != text.c_str();
}

bool LegacyBool(const std::string& text) {
    const std::string value = Lower(text);
    return value == "true" || value == "false" || value == "yes" ||
           value == "no" || value == "on" || value == "off" ||
           LegacyNumber(value);
}

bool ProviderKey(const std::string& key) {
    return key == "network" || key == "hoppie_logon" || key == "si_logon" ||
           key == "logon";
}

struct Line {
    std::string raw;
    std::string key;
    std::string value;
    bool equals = false;
};

template <typename Callback>
void Lines(const std::string& contents, Callback callback) {
    std::size_t start = 0;
    while (start < contents.size()) {
        const auto newline = contents.find('\n', start);
        const auto end = newline == std::string::npos ? contents.size() : newline + 1;
        Line line;
        line.raw = contents.substr(start, end - start);
        std::string body = line.raw;
        if (newline != std::string::npos) {
            body.pop_back();
            if (!body.empty() && body.back() == '\r') body.pop_back();
        }
        const auto trimmed = Trim(body);
        if (!trimmed.empty() && trimmed[0] != '#' && trimmed[0] != ';') {
            const auto eq = body.find('=');
            line.equals = eq != std::string::npos;
            line.key = Lower(Trim(body.substr(0, eq)));
            if (line.equals) line.value = body.substr(eq + 1);
        }
        callback(line);
        start = end;
    }
}

void Fail(ProviderConfig* config, const char* error) {
    config->valid = false;
    if (config->error.empty()) config->error = error;
}

FileRead InvalidRead(const char* error) {
    return {FileKind::Invalid, {}, error};
}

bool WriteError(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
}

bool ValidPath(const std::string& path) {
    return !path.empty() && path.find('\0') == std::string::npos;
}

bool NativePath(const std::string& path, fs::path* result) {
    if (!ValidPath(path)) return false;
    try {
        *result = fs::u8path(path);
        return true;
    } catch (const fs::filesystem_error&) {
        return false;
    } catch (const std::range_error&) {
        return false;
    }
}

// Check ancestors as well: ENOENT below a dangling symlink is not absence.
FileKind Classify(const fs::path& path) {
    if (path.empty()) return FileKind::Invalid;
    std::error_code ec;
    const auto leaf = fs::symlink_status(path, ec);
    if (!ec && fs::exists(leaf)) {
        const auto followed = fs::status(path, ec);
        return !ec && fs::is_regular_file(followed) ? FileKind::Regular
                                                   : FileKind::Invalid;
    }
    if (ec && ec != std::errc::no_such_file_or_directory) return FileKind::Invalid;
    auto ancestor = path.parent_path();
    while (!ancestor.empty()) {
        ec.clear();
        const auto status = fs::symlink_status(ancestor, ec);
        if (!ec && fs::exists(status)) {
            const auto followed = fs::status(ancestor, ec);
            return !ec && fs::is_directory(followed) ? FileKind::Absent
                                                    : FileKind::Invalid;
        }
        if (ec && ec != std::errc::no_such_file_or_directory) return FileKind::Invalid;
        const auto parent = ancestor.parent_path();
        if (parent == ancestor) return FileKind::Invalid;
        ancestor = parent;
    }
    return FileKind::Absent;
}

#ifdef _WIN32
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    bool Close() {
        const auto handle = value;
        value = INVALID_HANDLE_VALUE;
        return CloseHandle(handle) != FALSE;
    }
};

struct PrivateSecurity {
    std::vector<unsigned char> token;
    std::vector<unsigned char> acl;
    SECURITY_DESCRIPTOR descriptor{};
    SECURITY_ATTRIBUTES attributes{};

    bool Init() {
        Handle handle;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &handle.value)) return false;
        DWORD bytes = 0;
        GetTokenInformation(handle.value, TokenUser, nullptr, 0, &bytes);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) return false;
        token.resize(bytes);
        if (!GetTokenInformation(handle.value, TokenUser, token.data(), bytes, &bytes)) return false;
        const auto user = reinterpret_cast<TOKEN_USER*>(token.data());
        const DWORD aclBytes = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) +
                               GetLengthSid(user->User.Sid);
        acl.resize(aclBytes);
        const auto dacl = reinterpret_cast<ACL*>(acl.data());
        if (!InitializeAcl(dacl, aclBytes, ACL_REVISION) ||
            !AddAccessAllowedAce(dacl, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid) ||
            !InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorDacl(&descriptor, TRUE, dacl, FALSE) ||
            !SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) {
            return false;
        }
        attributes.nLength = sizeof(attributes);
        attributes.lpSecurityDescriptor = &descriptor;
        return true;
    }
};

bool WritableLeaf(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
    return (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                          FILE_ATTRIBUTE_DEVICE)) == 0;
}
#else
struct Descriptor {
    int value = -1;
    ~Descriptor() { if (value >= 0) ::close(value); }
    bool Close() {
        const int fd = value;
        value = -1;
        // Do not retry close after EINTR: the descriptor may already be closed.
        return ::close(fd) == 0;
    }
};

bool WritableLeaf(int parent, const std::string& leaf) {
    struct stat status{};
    if (::fstatat(parent, leaf.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0) {
        return S_ISREG(status.st_mode);
    }
    return errno == ENOENT;
}

bool SameFile(int parent, const std::string& leaf, const struct stat& expected) {
    struct stat status{};
    return ::fstatat(parent, leaf.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0 &&
           S_ISREG(status.st_mode) && status.st_dev == expected.st_dev &&
           status.st_ino == expected.st_ino;
}

bool UnchangedRead(const struct stat& before, const struct stat& after) {
    // Atomic replacement may unlink this still-open inode and change ctime;
    // that does not make the old, complete contents an inconsistent snapshot.
#ifdef __APPLE__
    return before.st_size == after.st_size &&
           before.st_mtimespec.tv_sec == after.st_mtimespec.tv_sec &&
           before.st_mtimespec.tv_nsec == after.st_mtimespec.tv_nsec;
#else
    return before.st_size == after.st_size &&
           before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
           before.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
#endif
}

bool PrivatePermissions(int fd) {
    if (::fchmod(fd, 0600) != 0) return false;
#ifdef __APPLE__
    // macOS extended ACLs can grant access despite mode 0600. Strip inherited
    // entries while the newly-created stage is still empty.
    acl_t empty = ::acl_init(0);
    if (!empty) return false;
    const int result = ::acl_set_fd_np(fd, empty, ACL_TYPE_EXTENDED);
    ::acl_free(empty);
    if (result != 0) return false;
#endif
    return true;
}
#endif

}  // namespace

const char* NetworkName(Network network) {
    switch (network) {
        case Network::Hoppie: return "HOPPIE";
        case Network::SayIntentions: return "SAYINTENTIONS";
    }
    return "UNKNOWN";
}

bool ValidSiKey(const std::string& key) {
    if (key.empty() || key.size() > 256) return false;
    return std::all_of(key.begin(), key.end(), [](unsigned char c) {
        return c >= 0x21 && c <= 0x7e && c != '\\' && c != '\'' && c != '"';
    });
}

std::string ProviderConfig::ActiveKey() const {
    switch (network) {
        case Network::Hoppie: return hoppieKey;
        case Network::SayIntentions: return siKey;
    }
    return {};
}

ProviderConfig ParseProviderPrefs(const std::string& fullContents) {
    ProviderConfig config;
    if (fullContents.size() > kMaxPrefsBytes) {
        config.selected = true;
        Fail(&config, "PREFS_TOO_LARGE");
        return config;
    }
    bool networkSeen = false;
    bool hoppieSeen = false;
    bool siSeen = false;
    bool aliasSeen = false;
    std::string alias;
    Lines(fullContents, [&](const Line& line) {
        if (!line.equals) {
            if (line.key == "network" || line.key == "hoppie_logon" || line.key == "si_logon") {
                config.selected = true;
                config.modern = true;
                Fail(&config, "PREFS_MISSING_EQUALS");
            }
            return;
        }
        if (!ProviderKey(line.key)) {
            const auto value = LegacyValue(line.value);
            if ((line.key == "debug_level" && LegacyNumber(value)) ||
                (line.key == "poll_fast" && LegacyBool(value)) || line.key == "callsign") {
                config.selected = true;
            }
            return;
        }
        config.selected = true;
        if (line.key != "logon") config.modern = true;
        bool* seen = line.key == "network" ? &networkSeen :
                     line.key == "hoppie_logon" ? &hoppieSeen :
                     line.key == "si_logon" ? &siSeen : &aliasSeen;
        if (*seen) {
            Fail(&config, "PREFS_DUPLICATE_FIELD");
            return;
        }
        *seen = true;
        if (line.key == "network") {
            const auto value = Trim(line.value);
            if (value == "HOPPIE") config.network = Network::Hoppie;
            else if (value == "SAYINTENTIONS") config.network = Network::SayIntentions;
            else Fail(&config, "PREFS_UNKNOWN_NETWORK");
        } else if (line.key == "si_logon") {
            config.siKey = line.value;
            if (!config.siKey.empty() && !ValidSiKey(config.siKey)) {
                Fail(&config, "PREFS_INVALID_SI_KEY");
            }
        } else {
            const auto value = LegacyValue(line.value);
            if (HasLineControl(value)) Fail(&config, "PREFS_INVALID_HOPPIE_KEY");
            if (line.key == "hoppie_logon") config.hoppieKey = value;
            else alias = value;
        }
    });
    if (!hoppieSeen) config.hoppieKey = alias;
    if (aliasSeen && ((config.network == Network::SayIntentions && !alias.empty()) ||
                     (config.network == Network::Hoppie && hoppieSeen && alias != config.hoppieKey))) {
        Fail(&config, "PREFS_CONFLICTING_ALIAS");
    }
    if (config.selected && config.ActiveKey().empty()) Fail(&config, "PREFS_EMPTY_ACTIVE_KEY");
    return config;
}

std::string SerializeProviderPrefs(const std::string& existing, Network network,
                                  const std::string& hoppieKey, const std::string& siKey) {
    if ((network != Network::Hoppie && network != Network::SayIntentions) ||
        HasLineControl(hoppieKey) || LegacyValue(hoppieKey) != hoppieKey ||
        (!siKey.empty() && !ValidSiKey(siKey)) ||
        existing.find('\0') != std::string::npos || existing.size() > kMaxPrefsBytes) {
        throw std::invalid_argument("PREFS_INVALID_SERIALIZE_INPUT");
    }
    std::string output;
    Lines(existing, [&](const Line& line) {
        if (!ProviderKey(line.key)) output += line.raw;
    });
    if (!output.empty() && output.back() != '\n') output += '\n';
    output += std::string("network=") + NetworkName(network) + "\nhoppie_logon=" + hoppieKey +
              "\nsi_logon=" + siKey + "\nlogon=" +
              (network == Network::Hoppie ? hoppieKey : std::string{}) + "\n";
    if (output.size() > kMaxPrefsBytes) throw std::invalid_argument("PREFS_TOO_LARGE");
    return output;
}

FileRead testing::ReadPrefsFileWithFirstChunkHook(const std::string& path,
                                                void (*afterFirstChunk)(void*), void* context) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(gPrefsFileMutex);
#endif
    fs::path nativePath;
    if (!NativePath(path, &nativePath)) return InvalidRead("PREFS_INVALID_PATH");
    const auto kind = Classify(nativePath);
    if (kind == FileKind::Absent) return {kind, {}, {}};
    if (kind == FileKind::Invalid) return InvalidRead("PREFS_INVALID_FILE");
    std::array<char, 16384> buffer{};
    std::string contents;
#ifdef _WIN32
    Handle file;
    file.value = CreateFileW(nativePath.c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) return InvalidRead("PREFS_READ_OPEN_FAILED");
    BY_HANDLE_FILE_INFORMATION before{};
    if (GetFileType(file.value) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.value, &before) ||
        (before.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return InvalidRead("PREFS_INVALID_FILE");
    }
    const auto size = (static_cast<unsigned long long>(before.nFileSizeHigh) << 32) |
                      before.nFileSizeLow;
    if (size > kMaxPrefsBytes) return InvalidRead("PREFS_TOO_LARGE");
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(file.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) {
            return InvalidRead("PREFS_READ_FAILED");
        }
        if (count == 0) break;
        if (count > kMaxPrefsBytes - contents.size()) return InvalidRead("PREFS_TOO_LARGE");
        contents.append(buffer.data(), count);
        if (afterFirstChunk) std::exchange(afterFirstChunk, nullptr)(context);
    }
    BY_HANDLE_FILE_INFORMATION after{};
    if (!GetFileInformationByHandle(file.value, &after) || contents.size() != size ||
        after.nFileSizeHigh != before.nFileSizeHigh || after.nFileSizeLow != before.nFileSizeLow ||
        CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime) != 0) {
        return InvalidRead("PREFS_INCOMPLETE_READ");
    }
#else
    Descriptor file;
    file.value = ::open(nativePath.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (file.value < 0) return InvalidRead("PREFS_READ_OPEN_FAILED");
    struct stat before{};
    if (::fstat(file.value, &before) != 0 || !S_ISREG(before.st_mode) || before.st_size < 0) {
        return InvalidRead("PREFS_INVALID_FILE");
    }
    if (static_cast<unsigned long long>(before.st_size) > kMaxPrefsBytes) {
        return InvalidRead("PREFS_TOO_LARGE");
    }
    for (;;) {
        const auto count = ::read(file.value, buffer.data(), buffer.size());
        if (count < 0) {
            if (errno == EINTR) continue;
            return InvalidRead("PREFS_READ_FAILED");
        }
        if (count == 0) break;
        if (static_cast<std::size_t>(count) > kMaxPrefsBytes - contents.size()) {
            return InvalidRead("PREFS_TOO_LARGE");
        }
        contents.append(buffer.data(), static_cast<std::size_t>(count));
        if (afterFirstChunk) std::exchange(afterFirstChunk, nullptr)(context);
    }
    struct stat after{};
    if (::fstat(file.value, &after) != 0 ||
        contents.size() != static_cast<unsigned long long>(before.st_size) ||
        !UnchangedRead(before, after)) {
        return InvalidRead("PREFS_INCOMPLETE_READ");
    }
#endif
    if (!file.Close()) return InvalidRead("PREFS_READ_CLOSE_FAILED");
    return {FileKind::Regular, std::move(contents), {}};
}

FileRead ReadPrefsFile(const std::string& path) {
    return testing::ReadPrefsFileWithFirstChunkHook(path, nullptr, nullptr);
}

bool WritePrefsAtomic(const std::string& path, const std::string& text, std::string* error) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(gPrefsFileMutex);
#endif
    if (error) error->clear();
    fs::path target;
    if (!NativePath(path, &target)) return WriteError(error, "PREFS_INVALID_PATH");
    if (text.size() > kMaxPrefsBytes) return WriteError(error, "PREFS_TOO_LARGE");
    const auto leaf = target.filename();
    if (leaf.empty() || leaf == "." || leaf == "..") return WriteError(error, "PREFS_INVALID_PATH");
#ifdef _WIN32
    if (!WritableLeaf(target)) return WriteError(error, "PREFS_INVALID_WRITE_TARGET");
    fs::path stage = target;
    stage += L".tmp";
    PrivateSecurity security;
    if (!security.Init()) return WriteError(error, "PREFS_PRIVATE_PERMISSIONS_FAILED");
    Handle file;
    file.value = CreateFileW(stage.c_str(), GENERIC_WRITE, 0, &security.attributes,
                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                             nullptr);
    if (file.value == INVALID_HANDLE_VALUE) return WriteError(error, "PREFS_STAGE_CREATE_FAILED");
    const auto fail = [&](const char* code) {
        if (file.value != INVALID_HANDLE_VALUE) file.Close();
        DeleteFileW(stage.c_str());
        return WriteError(error, code);
    };
    std::size_t offset = 0;
    while (offset < text.size()) {
        DWORD count = 0;
        const auto bytes = static_cast<DWORD>(std::min<std::size_t>(16384, text.size() - offset));
        if (!WriteFile(file.value, text.data() + offset, bytes, &count, nullptr) || count == 0) {
            return fail("PREFS_WRITE_FAILED");
        }
        offset += count;
    }
    if (!FlushFileBuffers(file.value)) return fail("PREFS_SYNC_FAILED");
    if (!file.Close()) return fail("PREFS_WRITE_CLOSE_FAILED");
    // Windows metadata readers/virus scanners can briefly block replacement.
    // Retry only sharing/access conflicts, with the target rechecked each time.
    for (unsigned attempt = 0;; ++attempt) {
        if (!WritableLeaf(target)) return fail("PREFS_INVALID_WRITE_TARGET");
        if (MoveFileExW(stage.c_str(), target.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        const DWORD code = GetLastError();
        if (attempt == 7 || (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION))
            return fail("PREFS_REPLACE_FAILED");
        Sleep(1);
    }
#else
    Descriptor parent;
    const auto directory = target.has_parent_path() ? target.parent_path() : fs::path(".");
    parent.value = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent.value < 0) return WriteError(error, "PREFS_PARENT_OPEN_FAILED");
    const auto name = leaf.string();
    if (!WritableLeaf(parent.value, name)) return WriteError(error, "PREFS_INVALID_WRITE_TARGET");
    const auto stage = name + ".tmp";
    Descriptor file;
    file.value = ::openat(parent.value, stage.c_str(),
                          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (file.value < 0) return WriteError(error, "PREFS_STAGE_CREATE_FAILED");
    struct stat staged{};
    if (::fstat(file.value, &staged) != 0) {
        // We created this exclusive stage; no target data has been changed.
        ::unlinkat(parent.value, stage.c_str(), 0);
        return WriteError(error, "PREFS_STAGE_STAT_FAILED");
    }
    const auto fail = [&](const char* code) {
        if (SameFile(parent.value, stage, staged)) ::unlinkat(parent.value, stage.c_str(), 0);
        return WriteError(error, code);
    };
    if (!PrivatePermissions(file.value)) return fail("PREFS_PRIVATE_PERMISSIONS_FAILED");
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto bytes = std::min<std::size_t>(16384, text.size() - offset);
        const auto count = ::write(file.value, text.data() + offset, bytes);
        if (count < 0) {
            if (errno == EINTR) continue;
            return fail("PREFS_WRITE_FAILED");
        }
        if (count == 0) return fail("PREFS_WRITE_FAILED");
        offset += static_cast<std::size_t>(count);
    }
    int synced;
    do { synced = ::fsync(file.value); } while (synced != 0 && errno == EINTR);
    if (synced != 0) return fail("PREFS_SYNC_FAILED");
    if (!file.Close()) return fail("PREFS_WRITE_CLOSE_FAILED");
    if (!SameFile(parent.value, stage, staged)) return fail("PREFS_STAGE_CHANGED");
    if (!WritableLeaf(parent.value, name)) return fail("PREFS_INVALID_WRITE_TARGET");
    if (::renameat(parent.value, stage.c_str(), parent.value, name.c_str()) != 0) {
        return fail("PREFS_REPLACE_FAILED");
    }
#endif
    return true;
}

}  // namespace yal
