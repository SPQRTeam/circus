#pragma once

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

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
        uint32_t channels = 0;
};

// Lock-free single-writer/multi-reader shared-memory ring buffer for a flat,
// runtime-sized payload, with an optional trivially-copyable Meta blob written
// once at configure() time (e.g. image width/height/channels, needed by a
// reader that doesn't otherwise know the payload's shape).
//
// Shared memory is just shared pages, not a wire protocol: bytes written by
// one process are already valid to any process that agrees on their meaning,
// so plain memcpy is sufficient (and fastest) -- no serialization step is
// needed or performed. Each slot holds exactly slot_bytes of opaque data,
// published under a single seq per write() call.
template <typename Meta = NoSharedMemoryMeta>
class SharedMemoryWriter {
    public:
        static_assert(std::is_trivially_copyable_v<Meta>, "SharedMemoryWriter<Meta> requires a trivially-copyable Meta");

        SharedMemoryWriter() = default;

        ~SharedMemoryWriter() {
            close_();
        }

        // slot_bytes: exact size in bytes of the payload in each slot, fixed for
        // the segment's lifetime.
        void configure(const std::string& path, size_t slot_bytes, Meta meta = {}, int ring_slots = 3) {
            if (ring_slots <= 0) {
                throw std::invalid_argument("Invalid shared-memory configuration");
            }
            const size_t total_bytes = sizeof(Header) + static_cast<size_t>(ring_slots) * slot_bytes;

            close_();

            const std::filesystem::path p(path);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }

            fd_ = open(path.c_str(), O_RDWR | O_CREAT, 0666);
            if (fd_ < 0) {
                throw std::runtime_error("Failed to open shared memory file: " + path);
            }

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
            if (header_->magic != kMagic || header_->version != kVersion || header_->slot_bytes != slot_bytes
                || header_->slot_count != static_cast<uint32_t>(ring_slots)) {
                std::memset(header_, 0, sizeof(Header));
                header_->magic = kMagic;
                header_->version = kVersion;
                header_->meta = meta;
                header_->slot_count = static_cast<uint32_t>(ring_slots);
                header_->slot_bytes = slot_bytes;
                header_->seq = 0;
            } else {
                // Segment already initialized with a compatible layout; keep it current.
                header_->meta = meta;
            }

            path_ = path;
        }

        bool isReady() const {
            return header_ != nullptr;
        }

        // In-place write, without an intermediate buffer: slot() returns the slot
        // that will be published next (readers keep seeing the previous one), the
        // caller fills it directly, then write() makes it visible to readers.
        // Returns nullptr if not configured or if T doesn't fit in a slot.
        template <typename T = uint8_t>
        T* slot() {
            static_assert(std::is_trivially_copyable_v<T>, "slot<T>() requires a trivially-copyable T");
            if (!header_ || sizeof(T) > header_->slot_bytes) {
                return nullptr;
            }
            const uint64_t next_seq = __atomic_load_n(&header_->seq, __ATOMIC_RELAXED) + 1;
            const uint32_t slot_idx = static_cast<uint32_t>(next_seq % header_->slot_count);
            uint8_t* slots_base = static_cast<uint8_t*>(map_ptr_) + sizeof(Header);
            return reinterpret_cast<T*>(slots_base + static_cast<size_t>(slot_idx) * header_->slot_bytes);
        }

        void write() {
            if (!header_) {
                return;
            }
            // RELEASE: everything written into the slot is visible before the new seq.
            __atomic_store_n(&header_->seq, __atomic_load_n(&header_->seq, __ATOMIC_RELAXED) + 1, __ATOMIC_RELEASE);
        }

    private:
        struct Header {
                uint32_t magic = 0;
                uint32_t version = 0;
                Meta meta{};
                uint32_t slot_count = 0;
                size_t slot_bytes = 0;
                uint64_t seq = 0;
        };

        static constexpr uint32_t kMagic = 0x5348514d;  // SHQM
        // v3 dropped the compile-time-typed head + trailing-chunk composite layout
        // (v2) in favor of one flat, runtime-sized slot per write() call. The bump
        // matters so a stale peer built against the old combined state+images
        // protocol can't be silently misread as speaking the new one.
        static constexpr uint32_t kVersion = 3;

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
