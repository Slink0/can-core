#pragma once
#include <cstdint>
#include <atomic>
#include <cstring>

namespace can_core {
    template <class T>
    class LatestValue{
        static_assert(std::is_trivially_copyable_v<T>, "LatestValue<T> needs a trivially copyable T");
        static constexpr std::size_t kWords = (sizeof(T) + 7) / 8;   // bytes rounded up to whole 8-byte words

        public:
            void write(const T& value) noexcept;
            bool read(T& out, uint64_t & seq) const noexcept;
        private:
            std::atomic<uint64_t> seq_ = 0;
            std::atomic<uint64_t> words_[kWords] = {};
    };

    template <class T>
    void LatestValue<T>::write(const T& value) noexcept {
        uint64_t buffer[kWords] = {0};
        std::memcpy(buffer, &value, sizeof(T));
        const uint64_t sequence = seq_.load(std::memory_order_relaxed);
        seq_.store(std::memory_order_relaxed);                // when odd, write in progress
        for(size_t i = 0; i < kWords; ++i ){
          words_[i].store(buffer[i], std::memory_order_release);
        };
        seq_.store(sequence + 2, std::memory_order_release);
    }

    template<class T>
    bool LatestValue<T>::read(T& out, uint64_t & seq) const noexcept {
        for(int attempt = 0; attempt < 1000; ++attempt) {
            const uint64_t sequential_lock = seq_.load(std::memory_order_acquire);
            if(sequential_lock == 0){           // nothing written
                return false;
            };
            if(sequential_lock & 1u){     // thread being written to
                continue;
            };
            uint64_t buf[kWords];
            for(size_t i = 0; i < kWords; ++i){
                buf[i] = words_[i].load(std::memory_order_acquire);
            };
            const uint64_t sequence_check = seq_.load(std::memory_order_relaxed);
            if(sequence_check != sequential_lock) continue;
            memcpy(&out, buf, sizeof(T));
            seq = sequential_lock;
            return true;
        };
        return false;
    };
}; // namespace can_core
