#include "storage/FileSystemImpl.h"

#include "platform/Log.h"
#include "SdPaths.h"
#include "util_string.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/magic.h>
#include <linux/msdos_fs.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <sys/xattr.h>
#endif

namespace
{
const char* kTag = "fs";
constexpr uint64_t kCardPollMs = 500;
#if defined(__linux__)
constexpr char kHiddenXattr[] = "user.polypi.hidden";
#endif

uint64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string homeDirectory()
{
    const char* home = std::getenv("HOME");
    return home != nullptr ? std::string(home) : std::string();
}

bool isDirectory(const std::string& path)
{
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// FAT long file names cannot hold these (FatFS answers FR_INVALID_NAME). Names created on the card
// stay FAT-compatible, so the directory can be copied to a real Tracker's card.
bool isValidNewName(const std::string& name)
{
    if (name.empty() || name.size() > FileSystemImpl::kMaxNameLen)
        return false;
    for (unsigned char c : name)
    {
        if (c < 0x20 || c == 0x7f || std::strchr("\"*:<>?|", c) != nullptr)
            return false;
    }
    return true;
}


bool endsWithNoCase(const std::string& name, const char* ext)
{
    size_t n = std::strlen(ext);
    return name.size() >= n && strcasecmp(name.c_str() + name.size() - n, ext) == 0;
}

bool isMacMetaFile(const std::string& name)
{
    return name.size() >= 2 && name[0] == '.' && name[1] == '_';
}

bool isMacMetaFolder(const std::string& name)
{
    return name == "__MACOSX";
}

// The hidden attribute of an entry, besides a leading dot.
bool hasHiddenAttribute(const std::string& path, const struct stat& st, bool onFat)
{
#if defined(__APPLE__)
    (void)path;
    (void)onFat;
    return (st.st_flags & UF_HIDDEN) != 0;
#elif defined(__linux__)
    (void)st;
    if (onFat)
    {
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0)
            return false;
        uint32_t attr = 0;
        bool hidden = ::ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attr) == 0 && (attr & ATTR_HIDDEN) != 0;
        ::close(fd);
        return hidden;
    }
    return ::getxattr(path.c_str(), kHiddenXattr, nullptr, 0) >= 0;
#else
    (void)path;
    (void)st;
    (void)onFat;
    return false;
#endif
}

bool setHiddenAttribute(const std::string& path, bool onFat)
{
#if defined(__APPLE__)
    (void)onFat;
    struct stat st;
    if (::stat(path.c_str(), &st) != 0)
        return false;
    return ::chflags(path.c_str(), st.st_flags | UF_HIDDEN) == 0;
#elif defined(__linux__)
    if (onFat)
    {
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0)
            return false;
        uint32_t attr = 0;
        bool ok = ::ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attr) == 0;
        if (ok)
        {
            attr |= ATTR_HIDDEN;
            ok = ::ioctl(fd, FAT_IOCTL_SET_ATTRIBUTES, &attr) == 0;
        }
        ::close(fd);
        return ok;
    }
    return ::setxattr(path.c_str(), kHiddenXattr, "1", 1, 0) == 0;
#else
    (void)path;
    (void)onFat;
    return false;
#endif
}

bool preadAll(int fd, void* buf, size_t len, uint64_t offset, size_t& done)
{
    done = 0;
    auto* p = static_cast<uint8_t*>(buf);
    while (done < len)
    {
        ssize_t n = ::pread(fd, p + done, len - done, static_cast<off_t>(offset + done));
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            break; // end of file
        done += static_cast<size_t>(n);
    }
    return true;
}
} // namespace

// ================================================================ root / mounting

FileSystemImpl::FileSystemImpl()
{
    asyncThread = std::thread([this] { asyncWorker(); });
}

FileSystemImpl::~FileSystemImpl()
{
    {
        std::lock_guard<std::mutex> lock(asyncMutex);
        asyncQuit = true;
    }
    asyncCv.notify_all();
    if (asyncThread.joinable())
        asyncThread.join();
    closeAllFiles();
    for (auto& r : regions)
    {
        if (r.second.fd >= 0)
            ::close(r.second.fd);
    }
}

std::string FileSystemImpl::defaultRoot()
{
    std::string home = homeDirectory();
    if (home.empty())
        home = ".";
    std::string root = home + "/PolyPI";
    // On a development machine ~/PolyPI may be this project's checkout: never use it as the card.
    struct stat st;
    if (::stat((root + "/CMakeLists.txt").c_str(), &st) == 0 && isDirectory(root + "/external/tracker-ce"))
        root = home + "/PolyPI-SD";
    return root;
}

bool FileSystemImpl::isUsableRoot(const std::string& path, std::string* why)
{
    auto fail = [&](const char* reason) {
        if (why != nullptr)
            *why = reason;
        return false;
    };
    if (path.empty())
        return fail("empty path");
    struct stat st;
    if (::stat(path.c_str(), &st) != 0)
        return fail("does not exist");
    if (!S_ISDIR(st.st_mode))
        return fail("not a directory");
    if (::access(path.c_str(), R_OK | W_OK | X_OK) != 0)
        return fail("not readable and writable");
    return true;
}

void FileSystemImpl::init(const std::string& rootPath)
{
    rootDir = rootPath;
    while (rootDir.size() > 1 && rootDir.back() == '/')
        rootDir.pop_back();
    lastCheckMs = nowMs();
    std::string why;
    if (isUsableRoot(rootDir, &why))
        mount();
    else
        PLOG_W(kTag, "SD card directory %s: %s - no card until it appears", rootDir.c_str(), why.c_str());
}

bool FileSystemImpl::setRoot(const std::string& rootPath)
{
    std::string path = rootPath;
    while (path.size() > 1 && path.back() == '/')
        path.pop_back();
    std::string why;
    if (!isUsableRoot(path, &why))
    {
        PLOG_W(kTag, "cannot use %s as the SD card: %s (keeping %s)", path.c_str(), why.c_str(),
               rootDir.c_str());
        return false;
    }
    PLOG_I(kTag, "SD card directory changes: %s -> %s", rootDir.c_str(), path.c_str());
    if (mounted)
        unmount(true);
    rootDir = path;
    lastCheckMs = nowMs();
    mount();
    if (mountCallback != nullptr)
        mountCallback(true);
    return true;
}

bool FileSystemImpl::checkRoot()
{
    return isUsableRoot(rootDir);
}

void FileSystemImpl::mount()
{
    rootIsFat = false;
#if defined(__linux__)
    struct statfs sfs;
    if (::statfs(rootDir.c_str(), &sfs) == 0 && sfs.f_type == MSDOS_SUPER_MAGIC)
        rootIsFat = true;
#endif
    mounted = true;
    SdPaths::resetCache();
    PLOG_I(kTag, "SD card mounted: %s%s", rootDir.c_str(), rootIsFat ? " (vfat)" : "");
    if (mountedHook)
        mountedHook(*this);
}

void FileSystemImpl::closeAllFiles()
{
    for (File& f : files)
    {
        if (f.fd >= 0)
        {
            ::close(f.fd);
            f.fd = -1;
        }
    }
    nesDir = DirListing{};
}

void FileSystemImpl::unmount(bool notify)
{
    waitAsyncRead();
    int open = openFileCount();
    if (open > 0)
        PLOG_W(kTag, "SD card unmounted with %d open file(s), now invalid", open);
    closeAllFiles();
    {
        std::lock_guard<std::mutex> lock(asyncMutex);
        for (auto& r : regions)
        {
            if (r.second.fd >= 0)
                ::close(r.second.fd);
        }
        regions.clear();
        nextCluster = 2;
    }
    mounted = false;
    SdPaths::resetCache();
    PLOG_I(kTag, "SD card unmounted: %s", rootDir.c_str());
    if (notify && mountCallback != nullptr)
        mountCallback(false);
}

void FileSystemImpl::update()
{
    uint64_t now = nowMs();
    if (now - lastCheckMs < kCardPollMs)
        return;
    lastCheckMs = now;
    bool present = checkRoot();
    if (mounted && !present)
    {
        PLOG_W(kTag, "SD card directory %s is gone: card ejected", rootDir.c_str());
        unmount(true);
    }
    else if (!mounted && present)
    {
        mount();
        if (mountCallback != nullptr)
            mountCallback(true);
    }
}

bool FileSystemImpl::isSdCardInserted()
{
    update();
    return mounted;
}

bool FileSystemImpl::remount()
{
    if (!mounted || !checkRoot())
        return false;
    // Nothing is cached about the directory; what the device re-reads is its FAT. Open files
    // become invalid, as there.
    unmount(false);
    mount();
    return true;
}

// ================================================================ paths

bool FileSystemImpl::resolve(const char* cardPath, Resolved& out, bool allowMissingLeaf)
{
    if (!mounted || cardPath == nullptr)
        return false;

    const char* p = cardPath;
    if (p[0] >= '0' && p[0] <= '9' && p[1] == ':') // FatFS drive prefix
        p += 2;

    std::vector<std::string> parts;
    std::string part;
    for (const char* c = p;; ++c)
    {
        if (*c == '/' || *c == '\\' || *c == '\0')
        {
            if (part == "..")
            {
                if (!parts.empty())
                    parts.pop_back();
            }
            else if (!part.empty() && part != ".")
            {
                parts.push_back(part);
            }
            part.clear();
            if (*c == '\0')
                break;
        }
        else
        {
            part += *c;
        }
    }

    out = Resolved{};
    std::string cur = rootDir;
    if (parts.empty())
    {
        out.path = cur;
        out.exists = true;
        out.isDir = true;
        return true;
    }

    for (size_t i = 0; i < parts.size(); ++i)
    {
        const std::string& name = parts[i];
        const bool last = i + 1 == parts.size();
        std::string candidate = cur + "/" + name;
        struct stat st;
        bool found = ::stat(candidate.c_str(), &st) == 0;
        if (!found)
        {
            // Case-insensitive lookup, as on FAT.
            if (DIR* d = ::opendir(cur.c_str()))
            {
                while (dirent* e = ::readdir(d))
                {
                    if (strcasecmp(e->d_name, name.c_str()) == 0 && std::strcmp(e->d_name, ".") != 0 &&
                        std::strcmp(e->d_name, "..") != 0)
                    {
                        std::string other = cur + "/" + e->d_name;
                        if (::stat(other.c_str(), &st) == 0)
                        {
                            candidate = other;
                            found = true;
                            break;
                        }
                    }
                }
                ::closedir(d);
            }
        }
        if (!found)
        {
            if (last && allowMissingLeaf && isValidNewName(name))
            {
                out.path = candidate;
                return true;
            }
            return false;
        }
        if (!last && !S_ISDIR(st.st_mode))
            return false;
        cur = candidate;
        if (last)
        {
            out.path = cur;
            out.exists = true;
            out.isDir = S_ISDIR(st.st_mode);
        }
    }
    return true;
}

std::string FileSystemImpl::hostPath(const char* cardPath)
{
    Resolved r;
    if (!resolve(cardPath, r, false) || !r.exists)
        return {};
    return r.path;
}

bool FileSystemImpl::readDir(const std::string& hostDir, std::vector<DirEntry>& out)
{
    out.clear();
    DIR* d = ::opendir(hostDir.c_str());
    if (d == nullptr)
        return false;
    while (dirent* e = ::readdir(d))
    {
        if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0)
            continue;
        size_t len = std::strlen(e->d_name);
        if (len > kMaxNameLen)
            continue; // FAT could not hold it either
        std::string full = hostDir + "/" + e->d_name;
        struct stat st;
        if (::stat(full.c_str(), &st) != 0)
            continue; // dangling symlink and the like
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
            continue;
        DirEntry entry;
        entry.name = e->d_name;
        entry.isDir = S_ISDIR(st.st_mode);
        entry.size = entry.isDir ? 0 : static_cast<uint64_t>(st.st_size);
        entry.hidden = e->d_name[0] == '.' || hasHiddenAttribute(full, st, rootIsFat);
        out.push_back(std::move(entry));
    }
    ::closedir(d);
    // FAT returns directory order (creation order); here readdir order is arbitrary, so make it
    // stable: case-insensitive by name.
    std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) {
        int c = strcasecmp(a.name.c_str(), b.name.c_str());
        return c != 0 ? c < 0 : a.name < b.name;
    });
    return true;
}

bool FileSystemImpl::openListing(const char* cardPath, DirListing& listing)
{
    listing = DirListing{};
    Resolved r;
    if (!resolve(cardPath, r, false) || !r.exists || !r.isDir)
        return false;
    if (!readDir(r.path, listing.entries))
        return false;
    listing.open = true;
    listing.cardPath = cardPath;
    return true;
}

// ================================================================ files

FileSystemImpl::File* FileSystemImpl::handleFile(FileHandle h)
{
    if (h == nullptr)
        return nullptr;
    auto* f = static_cast<File*>(h);
    if (f < &files[0] || f >= &files[kMaxOpenFiles] || !f->used)
        return nullptr;
    return f;
}

FileSystemImpl::File* FileSystemImpl::allocateFile()
{
    for (File& f : files)
    {
        if (!f.used)
        {
            f = File{};
            f.used = true;
            return &f;
        }
    }
    PLOG_W(kTag, "too many open files (%d)", kMaxOpenFiles);
    return nullptr;
}

void FileSystemImpl::freeFile(File* f)
{
    if (f == nullptr)
        return;
    if (f->fd >= 0)
        ::close(f->fd);
    *f = File{};
}

int FileSystemImpl::openFileCount() const
{
    int n = 0;
    for (const File& f : files)
        n += f.fd >= 0 ? 1 : 0;
    return n;
}

bool FileSystemImpl::isLocked(uint64_t dev, uint64_t ino, bool forWrite, const File* except) const
{
    for (const File& f : files)
    {
        if (&f == except || f.fd < 0 || f.dev != dev || f.ino != ino)
            continue;
        // FatFS: any number of readers, or one writer.
        if (forWrite || f.writable)
            return true;
    }
    return false;
}

std::tuple<bool, FileSystem::FileHandle> FileSystemImpl::openFile(const char* filepath,
                                                                  FileOpenMode openMode,
                                                                  FileHandle* fileHandle)
{
    // Handle bookkeeping exactly as platforms/imx/source/FileSystemImpl.cpp.
    File* f = nullptr;
    if (fileHandle == nullptr)
    {
        f = allocateFile();
    }
    else if (*fileHandle == nullptr)
    {
        f = allocateFile();
        *fileHandle = f;
    }
    else
    {
        f = handleFile(*fileHandle);
    }
    if (f == nullptr)
        return { false, nullptr };

    // SdFile::open closes what the handle had open first.
    if (f->fd >= 0)
    {
        ::close(f->fd);
        f->fd = -1;
    }

    const bool forWrite = openMode != kRead;
    bool ok = false;
    Resolved r;
    if (resolve(filepath, r, forWrite) && !(r.exists && r.isDir) && (r.exists || forWrite))
    {
        struct stat st;
        bool locked = r.exists && ::stat(r.path.c_str(), &st) == 0 &&
                      isLocked(static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino), forWrite, f);
        if (!locked)
        {
            int flags = O_CLOEXEC;
            switch (openMode)
            {
                case kWriteOpen:
                case kWriteAppend: flags |= O_RDWR | O_CREAT; break;
                case kWriteCreateNew: flags |= O_RDWR | O_CREAT | O_TRUNC; break;
                default: flags |= O_RDONLY; break;
            }
            int fd = ::open(r.path.c_str(), flags, 0666);
            if (fd >= 0 && ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
            {
                f->fd = fd;
                f->writable = forWrite;
                f->pos = openMode == kWriteAppend ? static_cast<uint64_t>(st.st_size) : 0;
                f->dev = static_cast<uint64_t>(st.st_dev);
                f->ino = static_cast<uint64_t>(st.st_ino);
                f->path = r.path;
                ok = true;
            }
            else if (fd >= 0)
            {
                ::close(fd);
            }
        }
    }

    if (!ok && fileHandle == nullptr)
    {
        freeFile(f);
        f = nullptr;
    }
    return { ok, f };
}

int32_t FileSystemImpl::readFile(void* destBuf, size_t bufLen, FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0 || destBuf == nullptr)
        return -1;
    size_t done = 0;
    if (!preadAll(f->fd, destBuf, bufLen, f->pos, done))
        return -1;
    f->pos += done;
    return static_cast<int32_t>(done);
}

int32_t FileSystemImpl::writeFile(const void* data, size_t dataSize, FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0 || !f->writable || (data == nullptr && dataSize != 0))
        return -1;
    const auto* p = static_cast<const uint8_t*>(data);
    size_t done = 0;
    while (done < dataSize)
    {
        ssize_t n = ::pwrite(f->fd, p + done, dataSize - done, static_cast<off_t>(f->pos + done));
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            if (done == 0)
                return -1;
            break;
        }
        done += static_cast<size_t>(n);
    }
    f->pos += done;
    return static_cast<int32_t>(done);
}

bool FileSystemImpl::seekFile(uint32_t pos, FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0)
        return false;
    struct stat st;
    if (::fstat(f->fd, &st) != 0)
        return false;
    uint64_t size = static_cast<uint64_t>(st.st_size);
    if (pos > size)
    {
        if (!f->writable)
        {
            f->pos = size; // FatFS: a read-only file is not expanded, the pointer stops at its end
            return true;
        }
        if (::ftruncate(f->fd, static_cast<off_t>(pos)) != 0) // FatFS expands a writable file
            return false;
    }
    f->pos = pos;
    return true;
}

bool FileSystemImpl::seekFileCur(int offset, FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0)
        return false;
    if (offset == 0)
        return true;
    int64_t target = static_cast<int64_t>(f->pos) + offset;
    if (target < 0 || target > UINT32_MAX)
        return false;
    return seekFile(static_cast<uint32_t>(target), fileHandle);
}

void FileSystemImpl::closeFile(FileHandle fileHandle, bool deleteOnClose)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr)
        return;
    if (f->fd >= 0)
    {
        ::close(f->fd);
        f->fd = -1;
    }
    if (deleteOnClose)
        freeFile(f);
}

void FileSystemImpl::endFile(FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0 || !f->writable)
        return;
    if (::ftruncate(f->fd, static_cast<off_t>(f->pos)) != 0)
        PLOG_W(kTag, "truncate %s failed: %s", f->path.c_str(), std::strerror(errno));
}

bool FileSystemImpl::isFileOpen(FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    return f != nullptr && f->fd >= 0;
}

size_t FileSystemImpl::getFileSize(const char* path)
{
    Resolved r;
    if (!resolve(path, r, false) || !r.exists || r.isDir)
        return 0;
    struct stat st;
    return ::stat(r.path.c_str(), &st) == 0 ? static_cast<size_t>(st.st_size) : 0;
}

size_t FileSystemImpl::getFileSize(FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    struct stat st;
    if (f == nullptr || f->fd < 0 || ::fstat(f->fd, &st) != 0)
        return 0;
    return static_cast<size_t>(st.st_size);
}

size_t FileSystemImpl::getFileAvailable(FileHandle fileHandle)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0)
        return 0;
    size_t size = getFileSize(fileHandle);
    return f->pos < size ? size - static_cast<size_t>(f->pos) : 0;
}

// ================================================================ directories and names

bool FileSystemImpl::exists(const char* path)
{
    Resolved r;
    return resolve(path, r, false) && r.exists;
}

bool FileSystemImpl::rename(const char* oldPath, const char* newPath)
{
    Resolved from, to;
    if (!resolve(oldPath, from, false) || !from.exists || from.path == rootDir)
        return false;
    if (!resolve(newPath, to, true))
        return false;
    struct stat st;
    if (::stat(from.path.c_str(), &st) != 0)
        return false;
    // FatFS refuses to rename an open file (FR_LOCKED).
    if (!from.isDir && isLocked(static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino), true, nullptr))
        return false;
    std::string target = to.path;
    if (to.exists)
    {
        struct stat st2;
        if (::stat(to.path.c_str(), &st2) != 0 || st2.st_dev != st.st_dev || st2.st_ino != st.st_ino)
            return false; // FR_EXIST
        // Same entry under another case: change the case to the one asked for.
        std::string leaf = newPath;
        size_t cut = leaf.find_last_of("/\\");
        if (cut != std::string::npos)
            leaf = leaf.substr(cut + 1);
        if (!isValidNewName(leaf))
            return false;
        target = to.path.substr(0, to.path.find_last_of('/') + 1) + leaf;
        if (target == from.path)
            return true;
    }
    if (::rename(from.path.c_str(), target.c_str()) != 0)
    {
        PLOG_D(kTag, "rename %s -> %s: %s", from.path.c_str(), target.c_str(), std::strerror(errno));
        return false;
    }
    return true;
}

bool FileSystemImpl::mkdir(uint8_t hidden, const char* path, bool /*pFlag: ignored, as on the device*/)
{
    Resolved r;
    if (!resolve(path, r, true))
        return false; // parent missing or bad name
    if (!r.exists)
    {
        if (::mkdir(r.path.c_str(), 0777) != 0 && errno != EEXIST)
        {
            PLOG_D(kTag, "mkdir %s: %s", r.path.c_str(), std::strerror(errno));
            return false;
        }
    }
    // An existing entry (even a file) counts as success: SdCard::mkdir ignores FR_EXIST.
    if (hidden && r.path != rootDir && !setHiddenAttribute(r.path, rootIsFat))
        PLOG_D(kTag, "cannot mark %s hidden", r.path.c_str());
    return true;
}

bool FileSystemImpl::remove(const char* path)
{
    Resolved r;
    if (!resolve(path, r, false) || !r.exists || r.path == rootDir)
        return false;
    if (r.isDir)
        return ::rmdir(r.path.c_str()) == 0; // only an empty directory, like f_unlink
    struct stat st;
    if (::stat(r.path.c_str(), &st) == 0 &&
        isLocked(static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino), true, nullptr))
        return false; // FR_LOCKED
    return ::unlink(r.path.c_str()) == 0;
}

bool FileSystemImpl::deleteTree(const std::string& hostDir, bool removeDir)
{
    DIR* d = ::opendir(hostDir.c_str());
    if (d == nullptr)
        return false;
    std::vector<std::string> names;
    while (dirent* e = ::readdir(d))
    {
        if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0)
            names.emplace_back(e->d_name);
    }
    ::closedir(d);

    // An entry may vanish once the list is taken, and that is no error: on a FAT or exFAT card mounted
    // by macOS, "._name" holds the extended attributes of "name" (macOS gives every file a program
    // creates com.apple.provenance) and goes away with it. Stopping there left the Workspace half
    // cleared, so an opened project got instruments of the projects opened before.
    for (const std::string& name : names)
    {
        std::string full = hostDir + "/" + name;
        struct stat st;
        if (::lstat(full.c_str(), &st) != 0)
        {
            if (errno == ENOENT)
                continue;
            return false;
        }
        if (S_ISDIR(st.st_mode))
        {
            if (!deleteTree(full, true))
                return false;
        }
        else
        {
            if (isLocked(static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino), true, nullptr))
                return false; // FatFS stops at a locked file
            if (::unlink(full.c_str()) != 0 && errno != ENOENT)
                return false;
        }
    }
    return !removeDir || ::rmdir(hostDir.c_str()) == 0;
}

bool FileSystemImpl::removeDirWithFiles(const char* path)
{
    Resolved r;
    if (!resolve(path, r, false) || !r.exists || !r.isDir)
        return false;
    // The card's root cannot be removed. (FatFS would empty it first and then fail; refusing
    // up front is safer.)
    if (r.path == rootDir)
        return false;
    return deleteTree(r.path, true);
}

bool FileSystemImpl::removeOnlyDirFiles(const char* path)
{
    Resolved r;
    if (!resolve(path, r, false) || !r.exists || !r.isDir)
        return false;
    return deleteTree(r.path, false);
}

// ================================================================ listings (SdDir in sdmmc/sd/SD.cpp)

bool FileSystemImpl::filterFileEntry(const DirEntry& e, const std::string& dirPath, enListFileFilter filter)
{
    if (e.hidden || e.name[0] == '.')
        return false;
    if (e.isDir && filter != enListFileFilter_folder && filter != enListFileFilter_all)
        return false;

    switch (filter)
    {
        case enListFileFilter_all: return true;
        case enListFileFilter_folder: return e.isDir && !isMacMetaFolder(e.name);
        case enListFileFilter_wave_inst:
        case enListFileFilter_wave:
        {
            if (e.name.size() < 5)
                return false;
            bool wav = endsWithNoCase(e.name, ".wav");
            bool pti = filter == enListFileFilter_wave_inst && endsWithNoCase(e.name, ".pti");
            if (!wav && !pti)
                return false;
            if (dirPath.size() + e.name.size() > 253)
                return false;
            return !isMacMetaFile(e.name);
        }
        case enListFileFilter_firmware:
        {
            constexpr char kFirmwareFileNameStart[] = "TrackerPlus";
            size_t prefix = std::strlen(kFirmwareFileNameStart);
            if (e.name.size() < prefix + 4)
                return false;
            if (e.name.compare(e.name.size() - 4, 4, ".ptf") != 0)
                return false;
            if (e.name.compare(0, prefix, kFirmwareFileNameStart) != 0)
                return false;
            return !isMacMetaFile(e.name);
        }
        case enListFileFilter_mod:
        {
            std::string low = e.name;
            for (char& c : low)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return low.find(".mod") != std::string::npos || low.find(".it") != std::string::npos;
        }
    }
    return false;
}

int FileSystemImpl::createFilesList(const char* path,
                                    uint8_t start_line,
                                    char** list,
                                    uint8_t list_length,
                                    uint16_t max_used_memory,
                                    enListFileFilter filter)
{
    DirListing dir;
    if (!openListing(path, dir))
        return kListError;

    for (uint8_t i = 0; i < list_length; i++)
    {
        delete[] list[i];
        list[i] = nullptr;
    }

    uint8_t n = start_line;
    if (max_used_memory < 255)
        return n;

    uint16_t memoryUsed = 0;
    for (const DirEntry& e : dir.entries)
    {
        if (n >= list_length)
            break;
        if (memoryUsed > max_used_memory - 255)
            break;
        if (!filterFileEntry(e, dir.cardPath, filter))
            continue;
        uint16_t len = static_cast<uint16_t>(e.name.size() + (e.isDir ? 2 : 1));
        list[n] = new char[len];
        memoryUsed += len;
        if (e.isDir)
        {
            list[n][0] = '/';
            std::memcpy(list[n] + 1, e.name.c_str(), e.name.size() + 1);
        }
        else
        {
            std::memcpy(list[n], e.name.c_str(), e.name.size() + 1);
        }
        n++;
    }
    return n;
}

int FileSystemImpl::createInstrumentsList(const char* path, char** list, uint8_t list_length, uint32_t* sizeOut)
{
    DirListing dir;
    if (!openListing(path, dir))
        return kListError;

    uint8_t n = 0;
    for (const DirEntry& e : dir.entries)
    {
        if (n >= list_length)
            break;
        if (e.hidden || e.name[0] == '.' || e.isDir)
            continue;
        const std::string& name = e.name;
        if (name.size() < 5 || !endsWithNoCase(name, ".pti"))
            continue;

        // "NN name.pti" or "N name.pti", N in 1..48
        const char* p = name.c_str();
        if (*p < '0' || *p > '9')
            continue;
        int idx = *p++ - '0';
        if (*p >= '0' && *p <= '9')
            idx = idx * 10 + (*p++ - '0');
        if (*p != ' ')
            continue;
        p++;
        if (idx < 1 || idx > 48)
            continue;
        idx--;
        if (idx >= list_length || list[idx] != nullptr)
            continue;

        int len = static_cast<int>(name.size() - (p - name.c_str())) - 4;
        if (len < 0)
            continue;
        list[idx] = new char[len + 1];
        std::memcpy(list[idx], p, len);
        list[idx][len] = 0;
        if (sizeOut != nullptr)
            *sizeOut += static_cast<uint32_t>(e.size);
        n++;
    }
    return n;
}

int FileSystemImpl::countContainedFiles(const char* path)
{
    DirListing dir;
    if (!openListing(path, dir))
        return 0;
    int n = 0;
    for (const DirEntry& e : dir.entries)
    {
        if (e.hidden || e.name[0] == '.')
            continue;
        if (!e.isDir)
        {
            if (e.name.size() < 5 || !endsWithNoCase(e.name, ".wav"))
                continue;
            if (dir.cardPath.size() + e.name.size() > 253)
                continue;
        }
        n++;
    }
    return n;
}

void FileSystemImpl::listDirContents(const char* dirPath,
                                     DirContentType contentType,
                                     std::function<bool(const char* name)> nameFilter,
                                     char* namesBuffer,
                                     int namesBufferSize,
                                     int maxNameLen,
                                     int& count,
                                     char** fileList)
{
    DirListing dir;
    if (fileList == nullptr || namesBuffer == nullptr || !openListing(dirPath, dir))
    {
        count = 0;
        return;
    }

    int listPos = 0;
    for (const DirEntry& e : dir.entries)
    {
        if (listPos >= count)
            break;
        if (e.hidden)
            continue;
        int nameLen;
        if (contentType == kFolders)
        {
            if (!e.isDir || isMacMetaFolder(e.name))
                continue;
            if (nameFilter != nullptr && !nameFilter(e.name.c_str()))
                continue;
            nameLen = static_cast<int>(e.name.size()) + 2;
        }
        else if (contentType == kFiles)
        {
            if (e.isDir || isMacMetaFile(e.name))
                continue;
            if (nameFilter != nullptr && !nameFilter(e.name.c_str()))
                continue;
            nameLen = static_cast<int>(e.name.size()) + 1;
        }
        else
        {
            continue;
        }

        if (nameLen > namesBufferSize)
            break;
        if (nameLen > maxNameLen)
            continue;

        fileList[listPos] = namesBuffer;
        char* dst = namesBuffer;
        if (e.isDir)
            *dst++ = '/';
        polystrncpy(dst, e.name.c_str(), maxNameLen + 1);

        namesBuffer += nameLen;
        namesBufferSize -= nameLen;
        listPos++;
    }
    count = listPos;

    std::sort(fileList, fileList + count, [](const char* a, const char* b) { return compareStrings(a, b); });
}

int FileSystemImpl::readNbFiles(const char* romPath)
{
    DirListing dir;
    if (!openListing(romPath, dir))
        return 0;
    return static_cast<int>(dir.entries.size());
}

bool FileSystemImpl::nesDir_open(const char* path)
{
    return openListing(path, nesDir);
}

bool FileSystemImpl::nesDir_readItem(char* path, uint8_t* isDir, uint8_t* isHid, uint32_t* size)
{
    if (!nesDir.open || nesDir.next >= nesDir.entries.size() || path == nullptr)
        return false;
    const DirEntry& e = nesDir.entries[nesDir.next++];
    if (isDir != nullptr)
        *isDir = e.isDir ? 1 : 0;
    if (isHid != nullptr)
        *isHid = e.hidden ? 1 : 0;
    if (size != nullptr)
        *size = static_cast<uint32_t>(e.size);
    std::memcpy(path, e.name.c_str(), e.name.size() + 1);
    return true;
}

void FileSystemImpl::nesDir_close()
{
    nesDir = DirListing{};
}

// ================================================================ fast seek + async sector reads

bool FileSystemImpl::enableFastSeek(FileHandle fileHandle,
                                    uint32_t* clmtBuffer,
                                    uint32_t clmtElementCount,
                                    uint32_t* outDatabaseSector,
                                    uint32_t* outSectorsPerCluster)
{
    File* f = handleFile(fileHandle);
    if (f == nullptr || f->fd < 0 || clmtBuffer == nullptr || clmtElementCount < 4)
        return false;
    struct stat st;
    if (::fstat(f->fd, &st) != 0)
        return false;

    const uint64_t clusterBytes = uint64_t(kSectorsPerCluster) * kSectorSize;
    uint64_t clusters64 = (static_cast<uint64_t>(st.st_size) + clusterBytes - 1) / clusterBytes;
    uint32_t clusters = static_cast<uint32_t>(std::max<uint64_t>(clusters64, 1));

    uint32_t first = 0;
    {
        std::lock_guard<std::mutex> lock(asyncMutex);
        auto key = std::make_pair(f->dev, f->ino);
        auto it = regions.find(key);
        if (it != regions.end() && it->second.clusterCount >= clusters)
        {
            first = it->second.firstCluster;
        }
        else
        {
            // A new (or grown) file gets a new range; an old range stays readable until remount,
            // since a read may still be in flight on it.
            uint64_t lastSector = kDatabaseSector + (uint64_t(nextCluster) - 2 + clusters) * kSectorsPerCluster;
            if (lastSector > UINT32_MAX)
                return false;
            int fd = ::dup(f->fd);
            if (fd < 0)
                return false;
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            if (it != regions.end())
            {
                // Keep the old descriptor alive under a synthetic key (closed at unmount).
                Region old = it->second;
                regions.erase(it);
                regions.emplace(std::make_pair(UINT64_MAX, uint64_t(old.firstCluster)), old);
            }
            Region r;
            r.firstCluster = nextCluster;
            r.clusterCount = clusters;
            r.path = f->path;
            r.fd = fd;
            regions.emplace(key, r);
            first = nextCluster;
            nextCluster += clusters;
        }
    }

    // Link map table as FatFS writes it: [items used, fragment length, first cluster, 0].
    clmtBuffer[0] = 4;
    clmtBuffer[1] = clusters;
    clmtBuffer[2] = first;
    clmtBuffer[3] = 0;
    if (outDatabaseSector != nullptr)
        *outDatabaseSector = kDatabaseSector;
    if (outSectorsPerCluster != nullptr)
        *outSectorsPerCluster = kSectorsPerCluster;
    return true;
}

bool FileSystemImpl::readSectorsAsync(uint8_t* buffer, uint32_t startSector, uint32_t sectorCount)
{
    if (buffer == nullptr || sectorCount == 0 || !mounted)
        return false;
    std::lock_guard<std::mutex> lock(asyncMutex);
    if (asyncBusy)
        return false; // kStatus_SDMMC_CardStatusBusy
    // Only sectors of a fast-seek region exist on the virtual volume.
    bool inRegion = false;
    for (const auto& kv : regions)
    {
        const Region& r = kv.second;
        uint64_t begin = kDatabaseSector + (uint64_t(r.firstCluster) - 2) * kSectorsPerCluster;
        uint64_t end = begin + uint64_t(r.clusterCount) * kSectorsPerCluster;
        if (startSector >= begin && uint64_t(startSector) + sectorCount <= end)
        {
            inRegion = true;
            break;
        }
    }
    if (!inRegion)
        return false;
    jobBuffer = buffer;
    jobSector = startSector;
    jobCount = sectorCount;
    asyncBusy = true;
    asyncHasResult = false;
    asyncCv.notify_all();
    return true;
}

void FileSystemImpl::asyncWorker()
{
    std::unique_lock<std::mutex> lock(asyncMutex);
    for (;;)
    {
        asyncCv.wait(lock, [this] { return asyncQuit || (asyncBusy && jobBuffer != nullptr); });
        if (asyncQuit)
            return;

        // Find the region again (it cannot go away while a job is busy: unmount waits).
        int fd = -1;
        uint64_t offset = 0;
        for (const auto& kv : regions)
        {
            const Region& r = kv.second;
            uint64_t begin = kDatabaseSector + (uint64_t(r.firstCluster) - 2) * kSectorsPerCluster;
            uint64_t end = begin + uint64_t(r.clusterCount) * kSectorsPerCluster;
            if (jobSector >= begin && uint64_t(jobSector) + jobCount <= end)
            {
                fd = r.fd;
                offset = (jobSector - begin) * uint64_t(kSectorSize);
                break;
            }
        }
        uint8_t* buffer = jobBuffer;
        size_t len = size_t(jobCount) * kSectorSize;
        lock.unlock();

        bool ok = false;
        if (fd >= 0)
        {
            size_t done = 0;
            ok = preadAll(fd, buffer, len, offset, done);
            if (ok && done < len)
                std::memset(buffer + done, 0, len - done); // past the end of file: the rest of a cluster
        }

        lock.lock();
        jobBuffer = nullptr;
        asyncResult = ok;
        asyncHasResult = true;
        asyncBusy = false;
        asyncCv.notify_all();
    }
}

bool FileSystemImpl::pollAsyncRead(bool* outSuccess)
{
    std::lock_guard<std::mutex> lock(asyncMutex);
    if (asyncBusy)
        return false;
    bool ok = asyncHasResult ? asyncResult : true;
    asyncHasResult = false;
    if (outSuccess != nullptr)
        *outSuccess = ok;
    return true;
}

bool FileSystemImpl::waitAsyncRead()
{
    std::unique_lock<std::mutex> lock(asyncMutex);
    asyncCv.wait(lock, [this] { return !asyncBusy; });
    bool ok = asyncHasResult ? asyncResult : true;
    asyncHasResult = false;
    return ok;
}

bool FileSystemImpl::isAsyncReadBusy()
{
    std::lock_guard<std::mutex> lock(asyncMutex);
    return asyncBusy;
}
