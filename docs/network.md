# 网络内存管理

每条接收流可持有一个 `packet_allocator`。默认构造时，当前线程上的多个分配器共享 `block_manager::local()`，各自维护写入偏移。管理器由创建线程负责分配和扩容，任意线程都可以读取和释放已经交接的包。

```cpp
#include <MaoTL/network/packet.hpp>
#include <algorithm>
#include <cassert>

int main() {
    using namespace maotl::network;
    packet_allocator writer;
    auto prefix = writer.allocate(1000);
    auto data = writer.allocate(9000);
    assert(data.offset() == 1000);

    // 三段长度依次为 3096、4096、1808。
    for (auto segment : data)
        std::ranges::fill(segment, std::byte{42});

    writer.reset();
    assert(data.size_bytes() == 9000);
}
```

## 配置 Block 大小

默认类型 `block_manager`、`block_handle`、`packet`、`packet_allocator`、`sender`、`reader` 使用 4096 字节 Block。需要其他大小时，使用对应的 `basic_*` 类模板：

```cpp
#include <MaoTL/network/sender.hpp>
#include <MaoTL/network/reader.hpp>

using namespace maotl::network;

constexpr std::size_t blockSize = 65536;
auto manager = basic_block_manager<blockSize>::create();
basic_packet_allocator<blockSize> allocator(manager);
basic_sender<blockSize> outgoing(manager);
basic_reader<blockSize> incoming(manager);
```

同一种 Block 大小的默认构造对象会共享当前线程对应的 Manager，不同大小使用各自独立的 Manager。一个 Pool 仍包含 256 个 Block，因此 4、16、64 和 256 KiB 对应的 Pool 数据容量分别为 1、4、16 和 64 MiB。Pool 按需创建，应用可根据实际载荷规模和连接数量取舍。

Block 大小大于零，并且必须满足引用计数及 Pool 大小可表示的编译期限制。实现根据 Block 大小自动选择 16 位或 32 位偏移和引用计数，支持 64 KiB 及更大的 Block。数据包的长度头与 Block 大小无关，不同端点可以使用不同大小。

## 分配和回收

- `block_manager::create()` 创建独立管理器，可传给 `packet_allocator`。每个 Pool 有 256 个 Block，每块默认提供 4096 字节。Pool 按需增长，保留到管理器析构。
- 在创建线程调用 `manager->allocate()`、`pool_count()` 和分配器的非空分配。跨线程调用这些接口会抛出 `std::logic_error`。移动分配器时管理器仍归原线程。协程切换线程后应使用目标线程自己的分配器。
- `manager->allocate()` 返回独占整块的 `block_handle`，通过 `bytes()` 访问。传入上一个 `block_id` 时，优先在同一 Pool 向右搜索并回绕，再按相同顺序搜索其他 Pool。编号可复用，仅用作位置提示。
- `writer.allocate(n)` 按总字节数分配，包头占用的字节也应计入。调用方负责校验协议长度，并在读取或发送前写入有效数据。零长度返回空包。
- 分配器保留一个尚未填满的尾块供下次使用。`writer.reset()` 或析构释放这份引用。已有包仍可使用。

## 数据包的生命周期

`packet` 和独立整块分配返回的 `block_handle` 只支持移动。每个包、分配器和独立整块句柄各自持有一份管理器强引用。

包的首块、块内的 `next` 和分配器的尾块都使用同一个 `block_owner` 类型。它用 `std::unique_ptr` 和自定义删除器管理一份块引用。包析构时根据长度逐段断开自己的连接，末块的出向连接留给后一个包。分配线程退出后，仍在使用的包继续维持管理器和 Pool 的生命周期。

每块记录所属 Pool 的稳定指针。最后一份引用释放时，回收线程直接清除该 Pool 原子位图的占用位。只有分配线程访问 Pool 目录和满载提示位图。分配时总会先检查首选 Pool，其他 Pool 按提示跳过满载项。搜索失败时先刷新提示并复查已有 Pool，再决定是否扩容。

迭代器解引用得到 `std::span<std::byte>`，遍历常量包得到 `std::span<const std::byte>`。迭代器和 span 借用包的内存，异步操作完成前应保留对应包。不同包可以在不同线程释放，即使它们共享首尾块。

## 按块收发

每条连接分别持有一个 `sender` 和一个 `reader`。默认使用当前线程的 Manager。两个方向维护独立的块链和首尾偏移，遵循 Manager 的线程归属。收发对象和 socket 需要在挂起的 I/O 完成前保持存活。

```cpp
#include <MaoTL/network/sender.hpp>
#include <MaoTL/network/reader.hpp>
#include <algorithm>

struct connection_buffers {
    // 在连接所属线程构造和使用。
    maotl::network::sender outgoing;
    maotl::network::reader incoming;

    void queue_packet(std::span<const std::byte> payload) {
        outgoing.enqueue(payload);
    }

    template <maotl::network::stream_socket Socket>
    void send_pending(Socket& socket, asio::error_code& error) {
        while (!outgoing.empty()) {
            auto count = outgoing.write_some(socket, error);
            if (error || count == 0)
                break;
        }
    }

    template <maotl::network::stream_socket Socket>
    std::optional<maotl::network::packet>
    receive_packet(Socket& socket, asio::error_code& error) {
        while (incoming.packet_count() == 0) {
            auto count = incoming.read_some(socket, error);
            if (error || count == 0)
                break;
        }
        return incoming.pop_packet();
    }
};
```

- `sender::enqueue(span)` 接收单个包的载荷，自动写入长度头，再将载荷复制到相邻的 Block。调用结束后即可复用原 span 的内存。
- `reader::prepare(limit)` 返回尾块的连续可写区间，最多包含 limit 字节。`commit(n)` 发布实际读入的 n 字节，允许短读和零字节。
- `sender::buffers(output)` 按块填充调用方提供的 Asio buffer 数组。每个描述符只覆盖有效数据。手动发送后调用 `consume(n)` 推进已发送偏移，完整发送的块会释放。
- `sender::write_some()` 每次提交最多 64 个当前配置大小的 Block，并根据实际发送字节数推进。其协程版本为 `async_write_some()`。
- 包头为单个 4 字节小端 `uint32_t`，值包含包头本身和数据的总长度。`encode_packet_size(size)` 生成对应包头，允许只有包头的空载荷包。reader 直接加载连续的整数包头，跨块包头先拼接四个字节。
- `reader::read_some()` 和 `async_read_some()` 直接读取尾块的剩余空间。可通过 limit 限制单次接收量。每次提交后 reader 自动解析已有的完整包，转交块引用和跨块连接并按序放入队列。长度不足的包留待后续读取。
- `reader::packet_count()` 返回完整包数量，`pop_packet()` 返回队首的 `std::optional<packet>`。由调用方移交给业务线程。 `size_bytes()` 和 `empty()` 描述还未组成完整包的接收字节。

同一方向只允许一个进行中的 socket 操作。发送异步操作挂起期间可以在所属线程追加新字节，已提交的发送区间在完成前必须保持有效。手动使用 `prepare/commit` 或 `buffers/consume` 时，调用方负责对应 I/O 的生命周期。已读出的 Packet 可以交付给其他线程。连接负责控制待收发数据的上限。

## Block 大小对匿名管道的影响

在 LyraLab 的匿名管道 RPC 实验中，保持 RPC 格式、请求内容和 QProcess 客户端一致。Helper 原型使用按 Block 大小配置的 reader/sender，直接 read 到接收块，并用 writev 发送待发块。各组均为 GCC 16.2.1 Release、Linux x86_64、AMD Ryzen AI 9 HX 370；系统默认匿名管道容量为 64 KiB。

每个配置预热后测试五轮并取中位数。Ping 每轮 40,000 次、批大小 128；4 KiB Echo 每轮 10,000 次、批大小 16。下表中的延迟是逐条往返，吞吐为批量完成的请求数。

| Block | Pool 数据容量 | Ping 延迟 (µs) | Ping 批量 (万次/s) | Echo 延迟 (µs) | Echo 批量 (万次/s) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4 KiB | 1 MiB | 3.27 | 233 | 4.98 | 44.4 |
| 16 KiB | 4 MiB | 3.18 | 262 | 4.88 | 60.5 |
| 64 KiB | 16 MiB | 3.31 | 253 | 5.26 | 46.1 |
| 256 KiB | 64 MiB | 3.11 | 260 | 5.02 | 43.3 |

此结果仅适用于该匿名管道 RPC 原型及相应载荷。实际吞吐还依赖系统管道容量、每次可读取字节数、批量写入策略和业务处理。4 KiB 继续作为默认 Block 大小；对于频繁的 KiB 级包，16 KiB 是值得测试的候选配置。
