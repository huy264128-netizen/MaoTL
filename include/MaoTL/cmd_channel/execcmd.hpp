#pragma once
namespace maotl::detail {
  template <typename T, typename... Args>
  concept is_command =
      requires(T &cmd, Args &...args) { cmd.execcmd(args...); };

  template <typename... Args> using exec_cmd_fn = void (*)(void *, Args &...);

  template <typename T, typename... Args>
    requires is_command<T, Args...>
  void exec_cmd(void *cmd, Args &...args) {
    static_cast<T *>(cmd)->execcmd(args...);
  }
} // namespace maotl::detail
