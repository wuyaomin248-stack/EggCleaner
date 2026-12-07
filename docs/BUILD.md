# 从源码构建

在 Windows x64 使用 Python 3.11 和 MinGW-w64 GCC。本仓库附有 Cabbird v1.2.1 的 28 份公共 SDK 头文件，不需要游戏客户端、私有声明或完整宿主源码。

在仓库根目录打开 PowerShell，确保 `python` 和 `gcc` 可用：

```powershell
python -m pip install -r requirements-dev.txt
python build.py --sdk sdk/include
python tests/check_lua.py

gcc -std=c11 -O2 -Wall -Wextra -Werror -I sdk/include tests/check_native.c -o out/check_native.exe -lm
& ./out/check_native.exe
```

运行包在 `out/EggCleaner/`，构建摘要在 `out/build-result.json`。`clean_script.h` 从 `clean.lua` 自动生成，修改 Lua 后重新构建。

构建包含严格编译、PE 导入与本地化校验。Lua 回归覆盖蛋状态、独立编号、发送前复查、回执/消失联合确认和不自动重发；原生回归覆盖选择、确认、超时和汇总显示。

测试模拟环境与当前游戏客户端分开，测试通过不代表所有客户端或服务器行为均已实测。发布二进制时提供对应源码并保留 [LICENSE](../LICENSE) 与 [NOTICE](../NOTICE.md)。
