#pragma once

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

#include "ipc/SharedMemoryWriter.h"  // for NoSharedMemoryMeta, ImageMeta

namespace spqr {

// Reader counterpart to SharedMemoryWriter<Meta> (external/circus/include/ipc/SharedMemoryWriter.h).
// Used when circus is the *reader* (e.g. commands written by simbridge). Must
// stay in sync with whatever writes the segment: same Header layout, same
// magic/version. Mirrors tools/simbridge/src/SharedMemoryReader.hpp -- kept
// as a separate copy on purpose, same duplication discipline used for the
// image Header struct.
template <typename Meta = NoSharedMemoryMeta>
class SharedMemoryReader {
    public:
        static_assert(std::is_trivially_copyable_v<Meta>, "SharedMemoryReader<Meta> requires a trivially-copyable Meta");

        SharedMemoryReader() = default;

        ~SharedMemoryReader() {
            close_();
        }

        void configure(const std::string& path) {
            path_ = path;
        }

        // Reads the Meta blob written at configure() time on the writer side.
        // Safe to call before any frame has been written (meta is set independently of seq).
        bool getMeta(Meta& out) {
            if (!isValid_()) {
                return false;
            }
            out = header_->meta;
            return true;
        }

        // Waits up to timeout for a slot newer than the last one read and copies it
        // into out, which must be exactly bytes long -- a size mismatch (e.g. a
        // segment written with a different payload) is rejected rather than
        // partially filled.
        bool waitAndRead(void* out, size_t bytes, std::chrono::microseconds timeout) {
            if (!isValid_() || header_->slot_bytes != bytes) {
                return false;
            }

            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>((std::chrono::steady_clock::now() + timeout).time_since_epoch()).count();
            const timespec deadline{ns / 1000000000, ns % 1000000000};

            int ret = pthread_mutex_lock(&header_->mutex);
            while (ret == 0 && header_->seq == last_seq_) {
                ret = pthread_cond_timedwait(&header_->condition, &header_->mutex, &deadline);
            }
            if (ret == EOWNERDEAD) {
                pthread_mutex_consistent(&header_->mutex);
            }
            const bool fresh = header_->seq != last_seq_;
            if (fresh) {
                std::memcpy(out, static_cast<const uint8_t*>(map_ptr_) + sizeof(Header), bytes);
                last_seq_ = header_->seq;
            }
            pthread_mutex_unlock(&header_->mutex);
            return fresh;
        }

    private:
        struct Header {
                uint32_t magic = 0;
                uint32_t version = 0;
                pthread_mutex_t mutex;
                pthread_cond_t condition;
                Meta meta{};
                size_t slot_bytes = 0;
                uint64_t seq = 0;
        };

        static constexpr uint32_t kMagic = 0x5348514d;  // SHQM
        // Must match SharedMemoryWriter::kVersion.
        static constexpr uint32_t kVersion = 4;

        bool isValid_() {
            return ensureMapped_() && header_->magic == kMagic && header_->version == kVersion
                && map_bytes_ >= sizeof(Header) + header_->slot_bytes;
        }

        bool ensureMapped_() {
            if (map_ptr_) {
                return true;
            }
            if (path_.empty()) {
                return false;
            }

            fd_ = open(path_.c_str(), O_RDWR);
            if (fd_ < 0) {
                return false;
            }

            struct stat st {};
            if (fstat(fd_, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(Header))) {
                close_();
                return false;
            }

            map_bytes_ = static_cast<size_t>(st.st_size);
            map_ptr_ = mmap(nullptr, map_bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
            if (map_ptr_ == MAP_FAILED) {
                map_ptr_ = nullptr;
                close_();
                return false;
            }
            header_ = static_cast<Header*>(map_ptr_);
            return true;
        }

        void close_() {
            if (map_ptr_) {
                munmap(map_ptr_, map_bytes_);
            }
            map_ptr_ = nullptr;
            header_ = nullptr;
            map_bytes_ = 0;
            if (fd_ >= 0) {
                close(fd_);
            }
            fd_ = -1;
        }

        std::string path_;
        int fd_ = -1;
        void* map_ptr_ = nullptr;
        size_t map_bytes_ = 0;
        Header* header_ = nullptr;
        uint64_t last_seq_ = 0;
};

}  // namespace spqr
