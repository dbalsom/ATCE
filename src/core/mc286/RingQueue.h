// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <array>
#include <cstddef>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace marty::mc286 {

// Reuse slots as entries leave the queue. Allocate more storage only when the queue outgrows its current capacity.
template<class T, size_t InlineCapacity> class RingQueue {
    static_assert(InlineCapacity && !(InlineCapacity & (InlineCapacity - 1)));
    static_assert(std::is_trivially_copyable_v<T>);
    std::array<T, InlineCapacity> local_{};
    std::vector<T> heap_;
    size_t head_ = 0, count_ = 0, mask_ = InlineCapacity - 1;
    T* data() { return heap_.data() ? heap_.data() : local_.data(); }
    const T* data() const { return heap_.data() ? heap_.data() : local_.data(); }
    void grow() {
        std::vector<T> expanded((mask_ + 1) * 2);

        for (size_t i = 0; i < count_; ++i) { expanded[i] = (*this)[i]; }

        heap_ = std::move(expanded);
        head_ = 0;
        mask_ = heap_.size() - 1;
    }
public:
    RingQueue() = default;
    RingQueue(const RingQueue&) = default;
    RingQueue& operator=(const RingQueue&) = default;
    RingQueue(RingQueue&& other) noexcept { *this = std::move(other); }
    RingQueue& operator=(RingQueue&& other) noexcept {
        if (this != &other) {
            local_ = std::move(other.local_);
            heap_ = std::move(other.heap_);
            head_ = std::exchange(other.head_, 0);
            count_ = std::exchange(other.count_, 0);
            mask_ = std::exchange(other.mask_, InlineCapacity - 1);
        }

        return *this;
    }
    bool empty() const { return count_ == 0; }
    size_t size() const { return count_; }
    T& operator[](size_t index) { return data()[(head_ + index) & mask_]; }
    const T& operator[](size_t index) const { return data()[(head_ + index) & mask_]; }
    T& front() { return data()[head_]; }
    const T& front() const { return data()[head_]; }
    T& back() { return (*this)[count_ - 1]; }
    const T& back() const { return (*this)[count_ - 1]; }
    void clear() { head_ = count_ = 0; }
    void push_back(T value) {
        if (count_ == mask_ + 1) { grow(); }

        (*this)[count_++] = value;
    }
    void pop_front() {
        --count_;
        head_ = count_ ? (head_ + 1) & mask_ : 0;
    }

    template<bool Const> class Iterator {
        using Queue = std::conditional_t<Const, const RingQueue, RingQueue>;
        Queue* queue_ = nullptr;
        size_t index_ = 0;
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using reference = std::conditional_t<Const, const T&, T&>;
        using pointer = std::conditional_t<Const, const T*, T*>;
        Iterator() = default;
        Iterator(Queue* queue, size_t index) : queue_(queue), index_(index) {}
        reference operator*() const { return (*queue_)[index_]; }
        pointer operator->() const { return &**this; }
        Iterator& operator++() { ++index_; return *this; }
        Iterator operator++(int) { const auto old = *this; ++*this; return old; }
        bool operator==(const Iterator& other) const { return queue_ == other.queue_ && index_ == other.index_; }
        bool operator!=(const Iterator& other) const { return !(*this == other); }
    };
    Iterator<false> begin() { return {this, 0}; }
    Iterator<false> end() { return {this, count_}; }
    Iterator<true> begin() const { return {this, 0}; }
    Iterator<true> end() const { return {this, count_}; }
};

} // namespace marty::mc286
