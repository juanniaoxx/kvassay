#include "kvcore/storage/dict.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kvcore {

namespace {

constexpr std::size_t kInitialBuckets = 8;
constexpr std::size_t kAllocationOverhead = 16;

std::uint64_t hash_key(std::string_view key) noexcept {
    // FNV-1a: small, deterministic, and independent of the process's hash seed.
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char byte : key) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    }
    return hash;
}

}  // namespace

Dict::~Dict() {
    free_all();
}

void Dict::free_all() noexcept {
    const auto release = [](std::vector<Node*>& table) {
        for (Node* node : table) {
            while (node != nullptr) {
                Node* next = node->next;
                delete node;
                node = next;
            }
        }
        table.clear();
    };
    release(buckets_);
    release(migrating_);
    size_ = 0;
    migrate_index_ = 0;
    elements_bytes_ = 0;
}

std::size_t Dict::estimated_memory_bytes() const noexcept {
    return elements_bytes_ + (buckets_.size() + migrating_.size()) * sizeof(Node*);
}

Dict::Node* Dict::find_node(std::string_view key) const noexcept {
    if (!buckets_.empty()) {
        Node* node = buckets_[hash_key(key) & (buckets_.size() - 1)];
        while (node != nullptr) {
            if (node->key == key) {
                return node;
            }
            node = node->next;
        }
    }
    if (!migrating_.empty()) {
        Node* node = migrating_[hash_key(key) & (migrating_.size() - 1)];
        while (node != nullptr) {
            if (node->key == key) {
                return node;
            }
            node = node->next;
        }
    }
    return nullptr;
}

void Dict::insert_node(std::vector<Node*>& table, Node* node) noexcept {
    const std::size_t index = hash_key(node->key) & (table.size() - 1);
    node->next = table[index];
    table[index] = node;
}

void Dict::expand_if_needed() {
    if (buckets_.empty()) {
        buckets_.assign(kInitialBuckets, nullptr);
        return;
    }
    if (!migrating_.empty() || size_ + 1 <= buckets_.size()) {
        return;
    }
    migrating_ = std::move(buckets_);
    buckets_.assign(migrating_.size() * 2, nullptr);
    migrate_index_ = 0;
}

void Dict::rehash_step() {
    if (migrating_.empty()) {
        return;
    }
    for (std::size_t step = 0; step < kRehashStep && migrate_index_ < migrating_.size(); ++step) {
        Node* node = migrating_[migrate_index_++];
        migrating_[migrate_index_ - 1] = nullptr;
        while (node != nullptr) {
            Node* next = node->next;
            node->next = nullptr;
            insert_node(buckets_, node);
            node = next;
        }
    }
    if (migrate_index_ >= migrating_.size()) {
        std::vector<Node*>().swap(migrating_);
        migrate_index_ = 0;
    }
}

Status Dict::set(std::string_view key, std::string_view value, std::int64_t expire_at_ms,
                 std::int64_t last_access_ms) {
    if (buckets_.empty()) {
        buckets_.assign(kInitialBuckets, nullptr);
    }
    Node* existing = find_node(key);
    if (existing != nullptr) {
        elements_bytes_ -= existing->entry.value.size();
        existing->entry.value.assign(value);
        existing->entry.expire_at_ms = expire_at_ms;
        existing->entry.last_access_ms = last_access_ms;
        elements_bytes_ += existing->entry.value.size();
        ++version_;
        rehash_step();
        return Status::ok();
    }

    expand_if_needed();
    Node* node = new Node;
    node->key.assign(key);
    node->entry.value.assign(value);
    node->entry.expire_at_ms = expire_at_ms;
    node->entry.last_access_ms = last_access_ms;
    insert_node(buckets_, node);
    ++size_;
    elements_bytes_ += sizeof(Node) + kAllocationOverhead + key.size() + value.size();
    ++version_;
    rehash_step();
    return Status::ok();
}

std::optional<Entry> Dict::get(std::string_view key) {
    return get(key, -1);
}

std::optional<Entry> Dict::get(std::string_view key, std::int64_t now_ms) {
    Node* node = find_node(key);
    if (node == nullptr) {
        return std::nullopt;
    }
    if (now_ms >= 0) {
        node->entry.last_access_ms = now_ms;
    }
    return node->entry;
}

bool Dict::erase(std::string_view key) {
    const auto erase_from = [&](std::vector<Node*>& table) {
        const std::size_t index = hash_key(key) & (table.size() - 1);
        Node** link = &table[index];
        while (*link != nullptr) {
            Node* node = *link;
            if (node->key == key) {
                *link = node->next;
                elements_bytes_ -= sizeof(Node) + kAllocationOverhead + node->key.size() +
                                   node->entry.value.size();
                delete node;
                --size_;
                ++version_;
                return true;
            }
            link = &node->next;
        }
        return false;
    };

    bool erased = false;
    if (!buckets_.empty()) {
        erased = erase_from(buckets_);
    }
    if (!erased && !migrating_.empty()) {
        erased = erase_from(migrating_);
    }
    if (erased) {
        rehash_step();
    }
    return erased;
}

std::vector<std::string> Dict::sample_keys(std::size_t n) const {
    std::vector<std::string> result;
    if (n == 0 || size_ == 0) {
        return result;
    }
    if (n >= size_) {
        result.reserve(size_);
        for (const std::vector<Node*>* table : {&buckets_, &migrating_}) {
            for (Node* node : *table) {
                for (Node* current = node; current != nullptr; current = current->next) {
                    result.push_back(current->key);
                }
            }
        }
        return result;
    }

    static thread_local std::mt19937_64 rng(0x4B56434FULL);
    const std::size_t total_buckets = buckets_.size() + migrating_.size();
    if (total_buckets == 0) {
        return result;
    }
    std::uniform_int_distribution<std::size_t> bucket_pick(0, total_buckets - 1);
    result.reserve(n);

    const std::size_t max_attempts = n * 100;
    for (std::size_t attempt = 0; attempt < max_attempts && result.size() < n; ++attempt) {
        const std::size_t pick = bucket_pick(rng);
        Node* node = nullptr;
        if (pick < buckets_.size()) {
            node = buckets_[pick];
        } else {
            node = migrating_[pick - buckets_.size()];
        }
        if (node == nullptr) {
            continue;
        }

        std::size_t chain_length = 0;
        for (Node* current = node; current != nullptr; current = current->next) {
            ++chain_length;
        }
        std::uniform_int_distribution<std::size_t> chain_pick(0, chain_length - 1);
        std::size_t offset = chain_pick(rng);
        while (offset-- > 0) {
            node = node->next;
        }
        if (std::find(result.begin(), result.end(), node->key) == result.end()) {
            result.push_back(node->key);
        }
    }
    return result;
}

std::uint64_t Dict::scan(std::uint64_t cursor, std::size_t count, std::vector<std::string>& out) {
    if (count == 0) {
        count = 1;
    }
    const std::size_t total_buckets = buckets_.size() + migrating_.size();
    if (cursor >= total_buckets) {
        return 0;
    }

    const std::size_t target_size = out.size() + count;
    std::size_t position = static_cast<std::size_t>(cursor);
    while (position < total_buckets && out.size() < target_size) {
        Node* node = nullptr;
        if (position < buckets_.size()) {
            node = buckets_[position];
        } else {
            node = migrating_[position - buckets_.size()];
        }
        for (Node* current = node; current != nullptr; current = current->next) {
            out.push_back(current->key);
        }
        ++position;
    }
    return position < total_buckets ? static_cast<std::uint64_t>(position) : 0;
}

}  // namespace kvcore
