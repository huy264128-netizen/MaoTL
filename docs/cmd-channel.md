# 批量命令通道（cmd_channel）

[返回文档首页](README.md) · [源码](../include/MaoTL/cmd_channel/cmd_channel.hpp)

`maotl::cmd_channel<ns, Args...>` 用于同一进程的单发送端、单接收端，以批次为单位发布命令。模板参数 ns 是命令命名空间的静态反射（`^^commands`），Args 是接收时传给命令的上下文参数类型。

## 快速使用

头文件为 `MaoTL/cmd_channel/cmd_channel.hpp`。

```cpp
#include <MaoTL/cmd_channel/cmd_channel.hpp>
#include <cassert>
#include <thread>

namespace commands {
    struct Add {
        int value;
        void execcmd(int& total) { total += value; }
    };
}

int main() {
    using Channel = maotl::cmd_channel<^^commands, int&>;
    Channel channel;
    channel.addto_buffer(commands::Add{2});
    channel.sender_buffer.push_back(
        Channel::make_cmd_struct(commands::Add{3}));
    channel.send_buffer();

    int total = 0;
    std::jthread receiver([&] { channel.recieve_all(total); });
    receiver.join();
    assert(total == 5);
}
```

命令命名空间中的命令类应提供可接受 `Args...` 左值上下文的 `execcmd` 方法。静态反射生成默认命令类型表并初始化每个通道实例的 vector 分发表，同一通道在各编译单元中须看到相同的一组完整命令类型定义。

## 接口

| API | 用途 |
| --- | --- |
| `addto_buffer(cmd)` | 复制或移动构造命令，加入发送暂存区 |
| `make_cmd_struct(cmd)` | 构造持有命令对象的记录，可手动加入 `sender_buffer` |
| `sender_buffer` | 发送端持有的公开暂存区，元素为移动独占记录 |
| `send_buffer()` | 一次发布全部暂存命令，空缓冲区直接返回 |
| `register_command<Command>(id)` | 注册或恢复指定 ID 的默认命令 |
| `set_handler<Command>(id, handler)` | 安装指定 ID 的自定义执行函数 |
| `unregister_command(id)` | 禁用指定 ID，保留其他 ID 的位置 |
| `addto_buffer(id, cmd)` / `make_cmd_struct(id, cmd)` | 使用显式 ID 构建或暂存命令 |
| `recieve_all(args...)` | 按批次发布顺序执行所有已可用的命令，队列为空时返回 |

接收函数的拼写为代码中的 `recieve_all`。命令可以包含 move-only 成员，记录使用独占指针持有命令对象。上下文在每次接收时提供，执行时以左值传给命令。

发送端独自访问 `sender_buffer` 并调用发送函数。接收端独自调用接收函数，执行期间禁止重入；所有访问完成后方可销毁通道。通道不可复制。

命令执行抛异常时，异常传给接收端调用者，本条记录随栈展开被释放，下次接收从后续命令继续。接收为空时会返回，调用方自行决定轮询、调度和等待机制。

## 动态分发

默认命令由反射初始化，各通道拥有独立的 vector 分发表。接收端可在两次 recieve_all 调用之间增加、替换或禁用命令。

```cpp
auto id = Channel::command_id<commands::Add>();
channel.set_handler<commands::Add>(id, [](commands::Add& command, int& total) {
  total -= command.value;
});
channel.unregister_command(id);
channel.register_command<commands::Add>(id);
```

可通过显式 ID 注册命名空间外的命令，再由发送端通过 addto_buffer(id, cmd) 提交。自定义 handler 必须可复制，接受 Command& 和 Args&...。分发表扩容和禁用不会改变其他命令的 ID。

命令记录保存类型信息，接收时检测 ID 是否存在和类型是否匹配。未注册或禁用的命令抛出 std::out_of_range，类型不符抛出 std::invalid_argument；后续命令仍可通过下一次 recieve_all 处理。注册变更只能由接收端在 recieve_all 调用之间进行。

## 函数式提交

```cpp
auto add = channel.bind<commands::Add>();
add(2);
add(3);
channel.send_buffer();
```

`bind<Command>()` 使用默认 ID，`bind<Command>(id)` 使用运行时注册的显式 ID。返回的 callable 将参数转发给 Command 的列表初始化，并将命令加入发送暂存区。发送端仍调用 send_buffer 发布批次。通道必须比 callable 存活更久。

## 实现

编译期反射将命令类型映射为编号和相应的类型擦除执行入口。发送端向暂存区追加记录，发布时在锁内与循环队列中的批次缓冲区交换；接收端在锁内取出一批，命令执行发生在锁外。已清空的批次缓冲区容量交回队列复用，队列容量需要时按倍数扩张。

测试见 [tests/cmd_channel.cpp](../tests/cmd_channel.cpp)。
