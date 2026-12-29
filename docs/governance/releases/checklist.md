> 状态：Current
> 适用版本：v0.3.0+
> 维护入口：docs/governance/

# 发布检查清单

从发布候选 PR 开始记录提交 SHA、CI 链接、安装包清单和验收结果。合入 `main` 后，按实际发布提交重新核对 GitHub Actions。历史案例见 [v0.3.0 发布复盘](../../plan/evidence/refactor-2026-12/release-v0.3.0-ci-fixes.md)。

按[操作手册](release-guide.md)执行。直接提交 main 时，在推送前完成候选检查，推送后保留同一 SHA 的验证记录。

记录字段包括发行编号、ABI、候选 SHA、main 最终 SHA、push 运行链接、手动发布运行链接、失败作业及重试结果、资产校验结果和遗留风险。

## 合入前

- [ ] 按[版本策略](version-policy.md)核对 ABI 和消费工程，运行 `python3 tools/release/check_version.py`、`python3 tools/release/check_docs.py --strict`。

- [ ] 同步 `VERSION`、`CMakeLists.txt` 项目版本、发布工作流版本与标签、`CHANGELOG.md` 和版本说明。核对发布资产的预期名称、平台、架构及变体。
- [ ] 逐项确认候选 PR 上的 `build-matrix`、`geometry-correctness`、`unified-routing`、`adaptive-reader`、`spatial-query`、`reader-only-surface-and-gdal-boundary`，以及 `release` 的验证、GDAL 版本矩阵和打包作业。路径过滤导致必要工作流未触发时，在候选提交上补跑对应工作流或等价验收并记录证据。PR 上预期跳过 macOS 和正式发布作业。发布前手动运行候选提交的 build-matrix 和 geometry-correctness，补齐 macOS 结果。
- [ ] 用干净检出和新的构建、安装目录覆盖 GDAL ON/OFF、独立 Linear/Hybrid、Unified、Adaptive 和 single-shared。用各作业的原始参数构建其安装清单中的全部目标。确认 Linux、macOS、Windows 和 Linux single-shared 均有成功结果。
- [ ] 在 Linux 的干净检出上运行 ASan、UBSan 和泄漏检测。核对必需样本来自 Git 跟踪文件，记录可选样本缺失导致的跳过数量和原因。可从跟踪样本独立运行的测试继续在 CI 执行。
- [ ] 逐一从独立消费者工程编译、链接并运行对应的已安装目标。消费者至少调用一个真实库入口。检查 Windows 下 MSVC 导入库、DLL 搜索路径和 Conda SDK 前缀，以及 Linux 下非系统 GDAL 的链接与运行路径。

## 打包与归档验收

- [ ] 下载候选 PR 生成的每个 ZIP/TGZ，解包到新的目录。核对包内的 `LICENSE`、`THIRD_PARTY_NOTICES.md`、CMake 配置和库文件。对归档条目先读取完整列表，再检查文件名，避免 `pipefail` 将提早关闭的管道视为归档失败。
- [ ] 从解包目录构建并运行对应消费者。带 GDAL 插件的包要确认插件能够被 `ogrinfo --formats` 加载。macOS 分别验证普通安装和 CPack 归档，用 `otool -L` 核对归档中的运行库和插件，确认 GDAL 路径可在目标机器解析且未嵌入构建机绝对路径。

每个 `release` 打包作业会在普通安装目录和解包目录分别构建、运行消费者。解包后还会核对版本说明，Unified 包通过 `ogrinfo --formats` 检查驱动加载，macOS 额外检查 GDAL 链接路径。

## 正式发布

- [ ] 确认最终发布 SHA。检查该提交的 `build-matrix` 和 `geometry-correctness` 均成功，再核对 `release` 的验证、版本矩阵和自动预检的五个打包作业。手动发布作业的门禁读取同一 SHA 的 `main` push 运行。被取消、跳过或未运行的必需检查需要补齐成功证据。
- [ ] 确认同名标签、Release 或草稿不存在，或已按[恢复步骤](troubleshooting.md)核对。main 推送的 publish 应跳过。
- [ ] 获得授权后从 main 手动触发一次 release，确认 workflow_dispatch 的 SHA 与批准提交一致。不要预先打标签。确认手动运行包含 macOS Unified 和全部七个包，任一失败均不得发布。

- [ ] 等待发布作业结束，核对远端标签解引用后的 SHA、GitHub Release 可见性、附件名称和数量。下载实际发布的包和 `SHA256SUMS.txt`，逐个核验哈希并记录结果。
- [ ] 如发布尝试只创建了标签，用 `git ls-remote --tags origin 'refs/tags/vX.Y.Z' 'refs/tags/vX.Y.Z^{}'` 核对标签提交。标签指向同一发布 SHA 时可以重试原发布作业。出现 SHA 不一致时先停止并查明来源。

## 失败处理

遇到空日志先看作业注释和执行步骤。参见[故障排查](troubleshooting.md)及 [v1.0.1 复盘](retrospective-v1.0.1.md)。

记录提交 SHA、工作流和作业链接、首条具体错误、复现参数及修复后的结果。区分依赖下载、配置、编译、链接、加载、测试、归档检查和发布失败。拿不到日志时保留待确认状态。候选进入完整验证后，先收齐本轮结果或确认明确故障，再提交对应修复，避免新推送取消旧候选尚未完成的证据。
