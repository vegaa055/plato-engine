// Events: typed messages from the systems that notice something to the systems that
// care, without either knowing the other.
//
//   struct Boosted { dvec3 position; dvec3 direction; };
//
//   ecs::add_events<Boosted>(world, ecs::EventCadence::Tick);    // once, at set-up
//
//   // A system sends (and declares .send_events<Boosted>()):
//   ecs::send_event(world, Boosted{.position = p, .direction = d});
//   // Another reads (and declares .read_events<Boosted>()):
//   for (const Boosted& boost : ecs::read_events<Boosted>(world, context)) { ... }
//
// Every reader sees every event once, in the order sent: each system keeps its own
// place in each queue (in its SystemContext), so readers never compete, and a system
// that runs twice before the next event sees nothing new the second time. Code outside
// systems keeps an EventCursor of its own and calls Events<T>::read(cursor).
//
// Events are kept for two updates of their queue, then dropped. The cadence says what
// an update is:
//   Frame   at the start of every frame (the schedule's Input phase). For events read
//           once per frame: by Extract, Render, the app, or Input systems.
//   Tick    at the end of every tick (after PostSim). For events read by the
//           simulation: kept through frames that run no tick, and while paused.
// So a reader that runs at least once per update of its queue misses nothing. An event
// sent before a reader's place in this update is read in the next one.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>

#include <entt/core/type_info.hpp>

#include <algorithm>
#include <span>
#include <utility>
#include <vector>

namespace plato::ecs {

enum class EventCadence : u8 { Frame, Tick };

/// How far a reader has read in a queue: the sequence number of the next event.
struct EventCursor {
    u64 next = 0;
};

/// A system's places in the queues it reads. Kept by the schedule, one per system.
class EventCursors {
public:
    template <class T>
    [[nodiscard]] EventCursor& get() {
        const entt::id_type type = entt::type_hash<T>::value();
        const auto found = std::ranges::find(cursors_, type, &Entry::type);
        if (found != cursors_.end()) {
            return found->cursor;
        }
        return cursors_.emplace_back(Entry{.type = type, .cursor = {}}).cursor;
    }

private:
    struct Entry {
        entt::id_type type = 0;
        EventCursor cursor;
    };
    std::vector<Entry> cursors_;
};

/// Events not read yet: those kept from the previous update, then this update's.
template <class T>
class EventRange {
public:
    class iterator {
    public:
        using value_type = T;
        using difference_type = std::ptrdiff_t;

        iterator() = default;
        iterator(std::span<const T> first, std::span<const T> second, usize index)
            : first_(first)
            , second_(second)
            , index_(index) {}

        [[nodiscard]] const T& operator*() const {
            return index_ < first_.size() ? first_[index_] : second_[index_ - first_.size()];
        }
        [[nodiscard]] const T* operator->() const { return &**this; }
        iterator& operator++() {
            ++index_;
            return *this;
        }
        iterator operator++(int) {
            iterator old = *this;
            ++index_;
            return old;
        }
        friend bool operator==(const iterator& a, const iterator& b) noexcept {
            return a.index_ == b.index_;
        }

    private:
        std::span<const T> first_;
        std::span<const T> second_;
        usize index_ = 0;
    };

    EventRange(std::span<const T> first, std::span<const T> second)
        : first_(first)
        , second_(second) {}

    [[nodiscard]] iterator begin() const { return {first_, second_, 0}; }
    [[nodiscard]] iterator end() const { return {first_, second_, size()}; }
    [[nodiscard]] usize size() const noexcept { return first_.size() + second_.size(); }
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

private:
    std::span<const T> first_;
    std::span<const T> second_;
};

/// One queue: a world resource, made by add_events().
template <class T>
class Events {
public:
    void send(T event) { current_.push_back(std::move(event)); }

    /// The events after `cursor`, oldest first; moves the cursor past them. A cursor
    /// that fell behind by more than two updates skips what was dropped.
    [[nodiscard]] EventRange<T> read(EventCursor& cursor) const {
        const u64 kept_from = previous_start_;
        const u64 next = std::max(cursor.next, kept_from);
        const u64 end = current_start_ + current_.size();
        cursor.next = end;
        const std::span<const T> previous(previous_);
        const std::span<const T> current(current_);
        const usize skip_previous = std::min<u64>(next - kept_from, previous.size());
        const usize skip_current = next > current_start_ ? next - current_start_ : 0;
        return {previous.subspan(skip_previous), current.subspan(skip_current)};
    }

    /// Drops the previous update's events; this update's become the previous.
    void update() {
        previous_start_ = current_start_;
        current_start_ += current_.size();
        previous_.swap(current_);
        current_.clear();
    }
    /// Drops every event (a new scene, say). Cursors stay valid.
    void clear() {
        current_start_ += current_.size();
        previous_start_ = current_start_;
        previous_.clear();
        current_.clear();
    }
    /// Events kept: the previous update's and this one's.
    [[nodiscard]] usize size() const noexcept { return previous_.size() + current_.size(); }

private:
    std::vector<T> previous_;
    std::vector<T> current_;
    u64 previous_start_ = 0; ///< sequence number of previous_[0]
    u64 current_start_ = 0;  ///< sequence number of current_[0]
};

/// The world's queues, so the schedule can update them without knowing their types.
struct EventQueues {
    struct Queue {
        EventCadence cadence = EventCadence::Frame;
        void (*update)(World& world) = nullptr;
        void (*clear)(World& world) = nullptr;
    };
    std::vector<Queue> queues;
};

/// Adds a queue for T to the world (once; later calls return it as it is).
template <class T>
Events<T>& add_events(World& world, EventCadence cadence) {
    auto& resources = world.resources();
    if (auto* existing = resources.template find<Events<T>>()) {
        return *existing;
    }
    if (!resources.template contains<EventQueues>()) {
        resources.template emplace<EventQueues>();
    }
    resources.template get<EventQueues>().queues.push_back(
        {.cadence = cadence,
         .update = [](World& w) { w.resources().template get<Events<T>>().update(); },
         .clear = [](World& w) { w.resources().template get<Events<T>>().clear(); }});
    return resources.template emplace<Events<T>>();
}

template <class T>
[[nodiscard]] Events<T>& events(World& world) {
    auto* queue = world.resources().template find<Events<T>>();
    PLATO_ASSERT(queue != nullptr, "no event queue for this type: call add_events first");
    return *queue;
}

template <class T>
void send_event(World& world, T event) {
    events<T>(world).send(std::move(event));
}

/// Updates the queues of one cadence. The schedule calls this; see the top of the file.
void update_events(World& world, EventCadence cadence);
/// Empties every queue.
void clear_events(World& world);

} // namespace plato::ecs
