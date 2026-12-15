#include <plato/core/memory/arena.hpp>

#include <cstring>

namespace plato {
namespace {

// Freed arena memory is filled with this in builds with asserts, so reading
// memory after reset() shows up as an obvious 0xCDCDCDCD pattern.
constexpr int freed_fill = 0xCD;

} // namespace

LinearArena::LinearArena(usize capacity)
    : buffer_(static_cast<std::byte*>(::operator new(capacity, std::align_val_t{cache_line_size})))
    , capacity_(capacity) {}

LinearArena::~LinearArena() {
    release();
}

LinearArena::LinearArena(LinearArena&& other) noexcept
    : std::pmr::memory_resource()
    , buffer_(std::exchange(other.buffer_, nullptr))
    , capacity_(std::exchange(other.capacity_, 0))
    , offset_(std::exchange(other.offset_, 0))
    , peak_(std::exchange(other.peak_, 0)) {}

LinearArena& LinearArena::operator=(LinearArena&& other) noexcept {
    if (this != &other) {
        release();
        buffer_ = std::exchange(other.buffer_, nullptr);
        capacity_ = std::exchange(other.capacity_, 0);
        offset_ = std::exchange(other.offset_, 0);
        peak_ = std::exchange(other.peak_, 0);
    }
    return *this;
}

void LinearArena::rewind(ArenaMarker marker) noexcept {
    PLATO_ASSERT(marker.offset <= offset_, "rewind to {} is past the current offset {}",
                 marker.offset, offset_);
#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    if (offset_ > marker.offset) {
        std::memset(buffer_ + marker.offset, freed_fill, offset_ - marker.offset);
    }
#endif
    offset_ = marker.offset;
}

void* LinearArena::do_allocate(usize bytes, usize alignment) {
    void* memory = try_allocate_bytes(bytes, alignment);
    if (memory == nullptr) {
        throw std::bad_alloc(); // std::pmr containers expect an exception
    }
    return memory;
}

void LinearArena::release() noexcept {
    if (buffer_ != nullptr) {
        ::operator delete(buffer_, std::align_val_t{cache_line_size});
        buffer_ = nullptr;
    }
}

} // namespace plato
