#pragma once

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace spqr {

// No metadata (default): use when the reader already knows how to interpret
// the payload (e.g. a fixed compile-time state struct).
struct NoSharedMemoryMeta {};

// Metadata for a segment carrying one or more camera frames: lets a reader
// discover each frame's shape at runtime, since the resolution comes from the
// MuJoCo model and so is not known at compile time.
struct ImageMeta {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t step = 0;       // bytes per row (of the Y plane for nv12)
        uint32_t bytes = 0;      // bytes of the whole frame
        char encoding[16] = {};  // ROS encoding: rgb8, nv12, 16UC1, 32FC1
};

// Single-writer/multi-reader shared-memory segment for a flat, runtime-sized
// payload, with an optional trivially-copyable Meta blob written once at
// configure() time (e.g. image width/height/channels, needed by a reader that
// doesn't otherwise know the payload's shape).
//
// Shared memory is just shared pages, not a wire protocol: bytes written by
// one process are already valid to any process that agrees on their meaning,
// so plain memcpy is sufficient (and fastest) -- no serialization step is
// needed or performed. The slot holds exactly slot_bytes of opaque data,
// published under a single seq per write() call.
template <typename Meta = NoSharedMemoryMeta>
class SharedMemoryWriter {
    public:
        static_assert(std::is_trivially_copyable_v<Meta>, "SharedMemoryWriter<Meta> requires a trivially-copyable Meta");

        SharedMemoryWriter() = default;

        ~SharedMemoryWriter() {
            close_();
        }

        // slot_bytes: exact size in bytes of the payload every write() call must
        // supply, fixed for the segment's lifetime.
        void configure(const std::string& path, size_t slot_bytes, Meta meta = {}) {
            const size_t total_bytes = sizeof(Header) + slot_bytes;

            close_();

            const std::filesystem::path p(path);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }

            fd_ = open(path.c_str(), O_RDWR | O_CREAT, 0666);
            if (fd_ < 0) {
                throw std::runtime_error("Failed to open shared memory file: " + path);
            }
            fchmod(fd_, 0666);

            if (ftruncate(fd_, static_cast<off_t>(total_bytes)) != 0) {
                close_();
                throw std::runtime_error("Failed to resize shared memory file: " + path);
            }

            map_bytes_ = total_bytes;
            map_ptr_ = mmap(nullptr, map_bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
            if (map_ptr_ == MAP_FAILED) {
                map_ptr_ = nullptr;
                close_();
                throw std::runtime_error("Failed to mmap shared memory file: " + path);
            }

            header_ = static_cast<Header*>(map_ptr_);
            if (header_->magic != kMagic || header_->version != kVersion || header_->slot_bytes != slot_bytes) {
                std::memset(header_, 0, sizeof(Header));
                initSync_();
                header_->meta = meta;
                header_->slot_bytes = slot_bytes;
                header_->version = kVersion;
                header_->magic = kMagic;
            } else {
                // Segment already initialized with a compatible layout; keep it current.
                header_->meta = meta;
            }

            path_ = path;
        }

        bool isReady() const {
            return header_ != nullptr;
        }
        // Writes bytes into the slot, published with a single seq bump. bytes must
        // equal the slot_bytes passed to configure(); a mismatch is dropped rather
        // than writing a partial slot.
        void write(const void* data, size_t bytes) {
            if (!header_ || bytes != header_->slot_bytes) {
                return;
            }

            if (pthread_mutex_lock(&header_->mutex) == EOWNERDEAD) {
                pthread_mutex_consistent(&header_->mutex);
            }
            std::memcpy(static_cast<uint8_t*>(map_ptr_) + sizeof(Header), data, bytes);
            ++header_->seq;
            pthread_cond_broadcast(&header_->condition);
            pthread_mutex_unlock(&header_->mutex);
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
        static constexpr uint32_t kVersion = 4;

        void initSync_() {
            pthread_mutexattr_t mutex_attr;
            pthread_mutexattr_init(&mutex_attr);
            pthread_mutexattr_setpshared(&mutex_attr, PTHREAD_PROCESS_SHARED);
            pthread_mutexattr_setrobust(&mutex_attr, PTHREAD_MUTEX_ROBUST);
            pthread_mutex_init(&header_->mutex, &mutex_attr);
            pthread_mutexattr_destroy(&mutex_attr);

            pthread_condattr_t cond_attr;
            pthread_condattr_init(&cond_attr);
            pthread_condattr_setpshared(&cond_attr, PTHREAD_PROCESS_SHARED);
            pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
            pthread_cond_init(&header_->condition, &cond_attr);
            pthread_condattr_destroy(&cond_attr);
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
            path_.clear();
        }

        int fd_ = -1;
        void* map_ptr_ = nullptr;
        size_t map_bytes_ = 0;
        Header* header_ = nullptr;
        std::string path_;
};

}  // namespace spqr
