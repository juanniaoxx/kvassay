#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kvcore/base/status.hpp"

namespace kvcore {

struct Entry {
    std::string value;
    std::int64_t expire_at_ms = -1;   ///< -1 表示永不过期
    std::int64_t last_access_ms = 0;  ///< 近似 LRU 的采样依据
};

/// 链地址哈希表 + 渐进式 rehash；SCAN 游标依赖稳定的桶编号。
class Dict {
public:
    Dict() = default;
    ~Dict();
    Dict(const Dict&) = delete;
    Dict& operator=(const Dict&) = delete;

    Status set(std::string_view key, std::string_view value, std::int64_t expire_at_ms,
               std::int64_t last_access_ms = 0);
    /// 非 const：命中过期键时就地删除（惰性删除）。
    std::optional<Entry> get(std::string_view key);
    /// 访问并更新近似 LRU 时间戳；`now_ms < 0` 表示只读不改时间。
    std::optional<Entry> get(std::string_view key, std::int64_t now_ms);
    bool erase(std::string_view key);

    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

    /// 节点、字符串和桶数组的估算占用，用于 maxmemory 水位控制。
    [[nodiscard]] std::size_t estimated_memory_bytes() const noexcept;
    /// 随机取 n 个 key，供主动过期与近似 LRU 采样使用。
    std::vector<std::string> sample_keys(std::size_t n) const;

    /// 每次写路径推进一步；处于 rehash 中时单次搬移 kRehashStep 个桶。
    void rehash_step();

    /// 返回下一个游标，0 表示一轮扫描结束；rehash 期间不重不漏。
    std::uint64_t scan(std::uint64_t cursor, std::size_t count, std::vector<std::string>& out);

    static constexpr std::size_t kRehashStep = 8;

private:
    struct Node {
        std::string key;
        Entry entry;
        Node* next = nullptr;
    };

    void expand_if_needed();
    void free_all() noexcept;
    [[nodiscard]] Node* find_node(std::string_view key) const noexcept;
    void insert_node(std::vector<Node*>& table, Node* node) noexcept;

    std::vector<Node*> buckets_;
    std::vector<Node*> migrating_;  ///< 非空表示正处于 rehash 中
    std::size_t migrate_index_ = 0;
    std::size_t size_ = 0;
    std::size_t elements_bytes_ = 0;
    std::uint64_t version_ = 0;  ///< scan 期间发生写入时自增，用于提示重试
};

}  // namespace kvcore
