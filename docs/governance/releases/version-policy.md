# 版本号与兼容性管理

维护者在发布候选阶段分别记录发行版本、源码兼容性、二进制兼容性与消费工程要求。建议不兼容的公开接口变更提升主版本，兼容功能提升次版本，兼容修复提升补丁号。v1.0.1 是已发布的例外，不能从补丁号推断可直接换库。

## 同步顺序

1. 以根目录 VERSION 的 X.Y.Z 为发行编号，同步 CMakeLists.txt 的 project。Git 标签与版本说明文件名使用 vX.Y.Z。
2. 核对 .github/workflows/release.yml 中 RELEASE_VERSION、RELEASE_TAG、publish 作业显示名称和 --notes-file。添加版本说明并更新[发布索引](README.md)、CHANGELOG 的版本日期和中英文首页的版本说明及下载链接。
3. 按 [FastGdbInstall.cmake](../../../cmake/FastGdbInstall.cmake) 的实际匹配策略更新消费端。目前使用 ExactVersion，需同步三个 examples 工程、tests/package_consumer、构建教程及版本说明中的 find_package 版本。
4. 从根目录运行 `python3 tools/release/check_version.py`。脚本核对上述固定格式，若改变发布流程或匹配策略，一并维护脚本与示例。

## ABI 决策

比较上个正式标签的已安装头文件、导出符号、对象布局和所有权边界。分别验证 Unified、底层 Reader 和插件。结构体大小相同也可能出现成员偏移或语义变化。用相同工具链编译旧调用方，再核对加载目标及运行结果。

v1.0.1 的发行包使用 1.0.1，运行库使用独立的 ABI 2。Linux 的 SONAME 是 libfast_gdb_runtime.so.2，macOS 使用兼容主版本 2，Windows 的 DLL 是 fast_gdb_runtime-2.dll。新版本不能机械地把 ABI 改成发行主版本。先判断是否需要更新 _fast_gdb_abi，并验证动态库版本、插件和导入库。使用全新的构建与安装目录，避免复用旧构建标识或旧库。

若需要重编，必须把迁移要求写在发布说明开头。已发布标签保持不变，后续修复单独编号。
