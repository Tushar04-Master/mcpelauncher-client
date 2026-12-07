#include <cstdio>
#include <cstring>
#include <cerrno>
#include <FileUtil.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#include <dirent.h>
#include <log.h>
#include <libc_shim.h>
#include <android/compat.h>
#include <jni.h>
#include "fake_assetmanager.h"

namespace {

// Assets at least this large are served from a read-only mapping instead of being
// copied into the heap. The saving is one full copy of the file plus the read
// syscalls, which matters most for the texture/audio/pack files that dominate
// startup.
const size_t assetMmapThreshold = 1024 * 1024;

size_t pageSize() {
    static const size_t size = (size_t)sysconf(_SC_PAGESIZE);
    return size;
}

// Fills out from an already open, already fstat'ed descriptor. Kept local so the
// mmap decision can share FileUtil's open/fstat instead of repeating them.
bool readAssetFd(int fd, size_t size, std::string& out) {
    out.resize(size);
    for (size_t o = 0; o < size;) {
        ssize_t res = ::read(fd, &out[o], size - o);
        if (res < 0) {
#ifndef NDEBUG
            Log::error("AAssetManager", "readAssetFd: read error %i\n", errno);
#endif
            return false;
        }
        if (res == 0)
            break;
        o += (size_t)res;
    }
    return true;
}

}

struct AAsset {
    std::string buffer;
    // Set when the asset is served from a mapping rather than the heap. Both paths
    // are null terminated and length exact, so callers cannot tell them apart.
    void* mapping = nullptr;
    size_t mappingLength = 0;
    off64_t offset = 0;

    const char* data() const {
        return mapping ? (const char*)mapping : buffer.c_str();
    }

    size_t size() const {
        return mapping ? mappingLength : buffer.size();
    }
};
struct AAssetDir {
    DIR *dir;
    dirent *ent;
    std::string dirname;
    std::string currentFileName;
};

FakeAssetManager::FakeAssetManager(std::string rootDir) {
    if(!rootDir.empty() && *rootDir.rbegin() != '/')
        rootDir += '/';
    this->rootDir = std::move(rootDir);
}

namespace fake_assetmanager {

AAssetManager *AAssetManager_fromJava(JNIEnv *env, jobject javaAssetManager) {
    return (AAssetManager *)javaAssetManager;
}

AAsset *AAssetManager_open(FakeAssetManager *amgr, const char *filename, int mode) {
    std::string fullPath;
    if(filename == NULL) {
#ifndef NDEBUG
        Log::trace("AAssetManager", "Opening file NULLPTR failed.\n");
#endif
        return nullptr;
    }

    if(filename[0] != '/') {
        fullPath = amgr->rootDir + filename;
    } else {
        // Ignore full paths, the game tries to open user data files with the AAssetManager
        return nullptr;
    }

#ifndef NDEBUG
    Log::trace("AAssetManager", "Opening file '%s' as '%s'\n", filename, fullPath.c_str());
#endif

    // Open once: the same descriptor backs either the mapping or the read.
    int fd = ::open(fullPath.c_str(), O_RDONLY);
    if(fd < 0) {
#ifndef NDEBUG
        Log::trace("AAssetManager", "Opening file '%s' failed.\n", fullPath.c_str());
#endif
        return nullptr;
    }
    struct stat st;
    if(::fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
#ifndef NDEBUG
        Log::trace("AAssetManager", "Opening file '%s' failed.\n", fullPath.c_str());
#endif
        ::close(fd);
        return nullptr;
    }
    size_t fileSize = (size_t)st.st_size;

    auto ret = new AAsset;
    // A mapping only works when the byte just past the data is readable and zero.
    // POSIX zero fills the rest of the page a file ends inside, so an unaligned
    // size gives us that terminator for free; a page-aligned size would need a
    // page that lies entirely past EOF (SIGBUS), so those stay on the read path.
    if(fileSize >= assetMmapThreshold && (fileSize % pageSize()) != 0) {
        void* mapped = ::mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0);
        if(mapped != MAP_FAILED) {
            ::close(fd);
            ret->mapping = mapped;
            ret->mappingLength = fileSize;
            return ret;
        }
#ifndef NDEBUG
        Log::trace("AAssetManager", "mmap failed for '%s', falling back to read.\n", fullPath.c_str());
#endif
    }

    std::string content;
    if(!readAssetFd(fd, fileSize, content)) {
        ::close(fd);
        delete ret;
        return nullptr;
    }
    ::close(fd);
    // move, not copy: content is about to die and the buffer has to outlive the
    // asset handle for the whole game session.
    ret->buffer = std::move(content);
    return ret;
}

AAssetDir *AAssetManager_openDir(FakeAssetManager *amgr, const char *dirname) {
    if(dirname == NULL) {
#ifndef NDEBUG
        Log::trace("AAssetManager", "Opening directory NULLPTR failed.\n");
#endif
        return nullptr;
    }

    std::string fullPath;
    if(dirname[0] != '/') {
        fullPath = amgr->rootDir + dirname;
    } else {
        // Ignore full paths, the game tries to open user data files with the AAssetManager
        return nullptr;
    }

#ifndef NDEBUG
    Log::trace("AAssetManager", "Opening directory '%s' as '%s'\n", dirname, fullPath.c_str());
#endif

    DIR *d = opendir(fullPath.c_str());
    if(!d)
        return nullptr;

    auto ret = new AAssetDir;
    ret->dir = d;
    ret->ent = nullptr;
    ret->dirname = dirname;
    return ret;
}

void AAsset_close(AAsset *asset) {
    if(asset) {
        if(asset->mapping)
            ::munmap(asset->mapping, asset->mappingLength);
        delete asset;
    }
}

int AAsset_isAllocated(AAsset *asset) {
    return true;
}

ssize_t AAsset_read(AAsset *asset, void *buf, size_t count) {
    if(asset->offset > (off64_t)asset->size()) {
        return 0;
    }
    size_t max_len = asset->size() - asset->offset;
    if(count > max_len) {
        count = max_len;
    }
    if(count == 0) {
        return 0;
    }
    memcpy(buf, asset->data() + asset->offset, count);
    asset->offset += count;
    return (ssize_t)count;
}

off64_t AAsset_seek64(AAsset *asset, off64_t offset, int whence) {
    off64_t cur_pos = asset->offset;
    off64_t max_pos = (off64_t)asset->size();
    off64_t new_offset;

    if(whence == SEEK_SET) {
        new_offset = offset;
    } else if(whence == SEEK_CUR) {
        new_offset = cur_pos + offset;
    } else if(whence == SEEK_END) {
        new_offset = max_pos + offset;
    }
    if(new_offset < 0 || new_offset > max_pos)
        return -1;
    asset->offset = new_offset;
    return new_offset;
}

off_t AAsset_seek(AAsset *asset, off_t offset, int whence) {
    return (off_t)AAsset_seek64(asset, offset, whence);
}

off64_t AAsset_getLength64(AAsset *asset) {
    return (off64_t)asset->size();
}

off_t AAsset_getLength(AAsset *asset) {
    return (off_t)asset->size();
}

off64_t AAsset_getRemainingLength64(AAsset *asset) {
    return (off64_t)(asset->size() - asset->offset);
}

off_t AAsset_getRemainingLength(AAsset *asset) {
    return (off_t)(asset->size() - asset->offset);
}

const void *AAsset_getBuffer(AAsset *asset) {
    return asset->data();
}

void AAssetDir_close(AAssetDir *assetDir) {
    if(assetDir)
        closedir(assetDir->dir);
    delete assetDir;
}

void AAssetDir_rewind(AAssetDir *assetDir) {
    rewinddir(assetDir->dir);
}

const char *AAssetDir_getNextFileName(AAssetDir *assetDir) {
    if(!assetDir)
        return nullptr;
    assetDir->ent = readdir(assetDir->dir);
    if(!assetDir->ent)
        return nullptr;
    std::string cname = assetDir->ent->d_name;
    if(cname == "." || cname == "..") {
        return AAssetDir_getNextFileName(assetDir);
    }
    assetDir->currentFileName = cname;
#ifndef NDEBUG
    Log::trace("AAssetDir", "'%s' getNextFileName '%s'\n", assetDir->dirname.data(), assetDir->currentFileName.data());
#endif
    return assetDir->currentFileName.data();
}

}  // namespace fake_assetmanager

void FakeAssetManager::initHybrisHooks(std::unordered_map<std::string, void *> &syms) {
    using namespace fake_assetmanager;
    syms["AAssetManager_fromJava"] = (void *)AAssetManager_fromJava;
    syms["AAssetManager_open"] = (void *)AAssetManager_open;
    syms["AAssetManager_openDir"] = (void *)AAssetManager_openDir;
    syms["AAsset_close"] = (void *)AAsset_close;
    syms["AAsset_isAllocated"] = (void *)AAsset_isAllocated;
    syms["AAsset_read"] = (void *)AAsset_read;
    syms["AAsset_seek64"] = (void *)AAsset_seek64;
    syms["AAsset_seek"] = (void *)AAsset_seek;
    syms["AAsset_getLength64"] = (void *)AAsset_getLength64;
    syms["AAsset_getLength"] = (void *)AAsset_getLength;
    syms["AAsset_getRemainingLength64"] = (void *)AAsset_getRemainingLength64;
    syms["AAsset_getRemainingLength"] = (void *)AAsset_getRemainingLength;
    syms["AAsset_getBuffer"] = (void *)AAsset_getBuffer;
    syms["AAssetDir_close"] = (void *)AAssetDir_close;
    syms["AAssetDir_rewind"] = (void *)AAssetDir_rewind;
    syms["AAssetDir_getNextFileName"] = (void *)AAssetDir_getNextFileName;
}
