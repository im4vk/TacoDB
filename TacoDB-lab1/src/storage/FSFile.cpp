#include "storage/FSFile.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cerrno>
#include <algorithm>

#include "utils/zerobuf.h"

namespace taco {

// Private constructor implementation
FSFile::FSFile(const std::string& path, int descriptor) 
    : fd(descriptor), filepath(path), is_open(true) {
    // Initialize file size
    struct stat st;
    if (fstat(fd, &st) == 0) {
        filesize = st.st_size;
    } else {
        filesize = 0;
    }
}

FSFile*
FSFile::Open(const std::string& path, bool o_trunc,
             bool o_direct, bool o_creat, mode_t mode) {
    int flags = O_RDWR;  // Always open for read/write
    
#ifdef O_DIRECT
    if (o_direct) flags |= O_DIRECT;
#else
    // O_DIRECT not available on macOS - ignore the flag
    (void)o_direct;  // suppress unused parameter warning
#endif
    if (o_trunc) flags |= O_TRUNC;
    if (o_creat) flags |= O_CREAT;

    // Reset errno before the syscall
    errno = 0;
    
    // Check if path is a directory first
    struct stat st;
    if (stat(path.c_str(), &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            errno = EISDIR;
            return nullptr;
        }
    } else if (errno != ENOENT) {
        // If stat failed with any error other than ENOENT, return that error
        return nullptr;
    }

    // Try to open the file
    int fd = open(path.c_str(), flags, mode);
    if (fd < 0) {
        // open() sets errno
        return nullptr;
    }

    try {
        return new FSFile(path, fd);
    } catch (...) {
        close(fd);
        throw;
    }
}

FSFile::~FSFile() {
    if (is_open) {
        Close();
    }
}

bool
FSFile::Reopen() {
    if (is_open) {
        Close();
    }

    errno = 0;  // Reset errno
    fd = open(filepath.c_str(), O_RDWR);
    if (fd < 0) {
        return false;
    }

    is_open = true;
    // Update cached file size
    struct stat st;
    if (fstat(fd, &st) == 0) {
        filesize = st.st_size;
    }
    return true;
}

void
FSFile::Close() {
    if (is_open) {
        int close_result = close(fd);
        if (close_result < 0) {
            LOG(kWarning, "Failed to close file: %s", strerror(errno));
        }
        is_open = false;
    }
}

bool
FSFile::IsOpen() const {
    return is_open;
}

void
FSFile::Delete() const {
    if (unlink(filepath.c_str()) != 0) {
        LOG(kWarning, "Failed to delete file: %s", strerror(errno));
    }
}

void
FSFile::Read(void *buf, size_t count, off_t offset) {
    if (!is_open) {
        LOG(kFatal, "Attempting to read from a closed file");
    }

    // O_DIRECT requires both the buffer size and offset to be aligned
    if (count % 512 != 0 || offset % 512 != 0) {
        LOG(kFatal, "Read request not aligned for direct I/O");
    }

    // Verify read is within file bounds
    if (offset < 0 || offset + count > Size()) {
        LOG(kFatal, "Read request out of bounds");
    }

    ssize_t bytes_read = pread(fd, buf, count, offset);
    if (bytes_read < 0) {
        LOG(kFatal, "Read failed: %s", strerror(errno));
    }
    if ((size_t)bytes_read != count) {
        LOG(kFatal, "Partial read occurred: read %zd of %zu bytes", bytes_read, count);
    }
}

void
FSFile::Write(const void *buf, size_t count, off_t offset) {
    if (!is_open) {
        LOG(kFatal, "Attempting to write to a closed file");
    }

    // O_DIRECT requires both the buffer size and offset to be aligned
    if (count % 512 != 0 || offset % 512 != 0) {
        LOG(kFatal, "Write request not aligned for direct I/O");
    }

    if (offset < 0 || offset + count > Size()) {
        LOG(kFatal, "Write request out of bounds");
    }

    ssize_t bytes_written = pwrite(fd, buf, count, offset);
    if (bytes_written < 0) {
        LOG(kFatal, "Write failed: %s", strerror(errno));
    }
    if ((size_t)bytes_written != count) {
        LOG(kFatal, "Partial write occurred: wrote %zd of %zu bytes", bytes_written, count);
    }
}

void
FSFile::Allocate(size_t count) {
    if (!is_open) {
        LOG(kFatal, "Attempting to allocate on a closed file");
    }

    off_t current_size = Size();

    // Try using fallocate first
    if (fallocate_zerofill_fast(fd, current_size, count)) {
        filesize = current_size + count;
        return;
    }

    // If fallocate failed with EOPNOTSUPP or not available, fall back to writing zeros
    if (errno == 0 || errno == EOPNOTSUPP) {
        size_t remaining = count;
        off_t write_offset = current_size;
        
        while (remaining > 0) {
            size_t to_write = std::min(remaining, g_zerobuf_size);
            ssize_t written = pwrite(fd, g_zerobuf, to_write, write_offset);
            
            if (written < 0 || (size_t)written != to_write) {
                LOG(kFatal, "Failed to write zeros during allocation: %s", strerror(errno));
            }
            
            remaining -= written;
            write_offset += written;
        }

        // After successful allocation, update file size
        filesize = current_size + count;
    } else {
        LOG(kFatal, "Allocation failed: %s", strerror(errno));
    }
}

size_t
FSFile::Size() const noexcept {
    if (!is_open) {
        return 0;
    }
    return filesize;
}

void
FSFile::Flush() {
    if (!is_open) {
        LOG(kFatal, "Attempting to flush a closed file");
    }

#ifdef __linux__
    if (fdatasync(fd) != 0) {
        LOG(kFatal, "Failed to flush file: %s", strerror(errno));
    }
#else
    // Use fsync on macOS instead of fdatasync
    if (fsync(fd) != 0) {
        LOG(kFatal, "Failed to flush file: %s", strerror(errno));
    }
#endif
}

}   // namespace taco