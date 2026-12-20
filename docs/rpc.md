# RPC 通道

`maotl::rpc_channel<ns, Args...>` 使用命令命名空间的静态反射初始化每个通道实例的 vector 分发表，并通过 serde 将命令、返回值转换为字节序列。调用方负责传输及分帧。

```cpp
#include <MaoTL/rpc/rpc_channel.hpp>

namespace commands {
  struct Add {
    using result_type = int;
    int value;
    int execcmd(int& total) { return total += value; }
  };
}

using Channel = maotl::rpc_channel<^^commands, int&>;

int main() {
  Channel client;
  auto call = client.call(commands::Add{2});

  int total = 0;
  Channel server;
  auto reply = server.dispatch(call.bytes, total);
  client.receive(reply);
  return call.result.get() == 2 ? 0 : 1;
}
```

命令需要声明 `result_type`，且 `execcmd` 的返回类型与它一致。支持 void 返回值，成功响应的载荷为空。

- `call()` 返回请求 ID、已编码请求以及 future。调用端通过实际传输发送 bytes。
- `dispatch()` 是实例方法，接收一条完整请求，执行命令并返回已编码响应。
- `receive()` 接收一条完整响应并完成对应 future，允许响应乱序到达。未知或重复的响应返回 false。
- `cancel()` 以指定异常结束本地等待。通道析构后，尚未完成的 future 报 broken promise。取消不会撤回已发送请求。
- 每个通道实例由同一线程访问。传输断开时由调用端负责取消等待或销毁通道。

## 动态分发表

默认按命令命名空间的反射顺序注册命令。分发表是每个实例独立的 vector，运行时可以修改：

```cpp
auto id = Channel::command_id<commands::Add>();
server.set_handler<commands::Add>(id, [](commands::Add& command, int& total) {
  return total -= command.value;
});
server.unregister_command(id);
server.register_command<commands::Add>(id);
```

- `register_command<Command>(id)` 将指定 ID 注册或恢复为命令的默认 execcmd。也可注册命名空间外的命令。
- `set_handler<Command>(id, handler)` 安装可复制的可调用对象，接受 Command& 和 Args&...，返回 result_type。可捕获状态。
- `unregister_command(id)` 禁用该 ID，保留其他 ID 对应的槽位。
- `call(id, command)` 使用双方约定的显式 ID，适用于运行时注册的命令。`call(command)` 继续使用反射确定的默认 ID。

注册时按需扩展 vector；空槽位和已禁用的槽位返回 unknown_command。注册操作与 dispatch 在同一线程进行，且须在 dispatch 调用之间执行。更换 ID 对应的命令类型前，两端需要协调协议并处理所有旧请求。

## 函数式调用

```cpp
auto add = client.bind<commands::Add>();
auto request = add(2);  // 构造 Add{2} 并返回 rpc_call<int>
```

动态注册命令可以使用 `client.bind<Command>(id)`。bind 返回的 callable 将参数完美转发给 Command 的列表初始化，调用时沿用 call 的序列化、请求 ID 和 future 处理。调用方仍然负责发送 request.bytes 和接收响应。通道必须比 callable 存活更久。

## 消息格式

请求字段顺序为 request_id、command_id、content；响应为 request_id、error_code、content。两个固定字段均为 uint64_t，content 是 vector<byte>，serde 使用 uint64_t 长度前缀。因此两种消息均具有 24 字节固定头部，随后是序列化载荷。

错误码 0 表示成功，1 表示未知命令，2 表示参数解码失败，3 表示执行或结果编码失败。非零错误码通过 future 抛出 rpc_error。外层消息截断或包含多余字节时，dispatch/receive 抛出解码异常。

命令 ID 使用现有 cmd_channel 的反射类型顺序。两端须使用相同命令定义和原生 serde 编码约定。命令集合、成员顺序或类型变更可能破坏协议兼容性。跨平台或独立版本部署需要应用定义版本和稳定 ID。

字节流传输需自行提供消息边界，例如 network sender/reader 的 4 字节长度头。接收端负责限制包大小与 serde 输入规模。
