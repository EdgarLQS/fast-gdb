# CI 与发布故障排查

先记录 SHA、事件类型、运行 ID、作业 ID、尝试次数和第一条具体错误。重跑同一个运行会产生新的作业 ID。先看 Summary 的 Annotations，再看失败步骤和日志。

```bash
gh run view RUN_ID --json headSha,event,status,conclusion,jobs
gh run view RUN_ID --json jobs --jq '.jobs[] | {name, databaseId, conclusion}'
gh run view RUN_ID --log-failed
```

在仓库根目录执行，替换 RUN_ID。重试的 JOB_ID 取自 databaseId，避免直接复制网页地址中的编号。没有日志时先核对是否真正执行过步骤。仅凭红色状态或日志下载 404 无法判断源码有错。

| 现象 | 重点证据 | 处理 |
|---|---|---|
| queued 或等待 hosted runner | Requested labels、容量提示、Runner 是否上线 | 已在排队时等待，避免重复派发 |
| cancelled 且没有执行步骤 | 检查是否由新提交取消、手动取消、容量不足或权限问题造成 | 新提交取代旧任务时检查最新 SHA。容量不足时重跑原作业。权限问题先查仓库设置 |
| 下载或依赖安装失败 | 首个 HTTP、Conda、Homebrew 错误 | 区分瞬时网络异常与不存在的依赖版本 |
| 配置、编译、链接失败 | CMake 生成器、SDK、首个 compiler 或 linker 错误 | 用相同平台、构建开关及工具链复现，检查头文件大小写与符号导出 |
| 测试、加载失败 | ctest 日志、动态库路径和 GDAL 版本 | 对失败测试使用 ctest -R 与 --output-on-failure，核对对应 DLL、RPATH、插件及样本 |
| 安装成功但打包失败 | 解包目录下的消费者与 notices 步骤 | 使用全新前缀，检查 CMake 导出、许可证、版本说明和 macOS 的 otool -L |
| publish 跳过 | event、ref 和依赖作业结论 | push 或 PR 正常跳过。手动运行必须选 main 并处理失败的上游任务 |
| 发布门禁找不到成功记录 | 同 SHA 的 main push 事件 | 核对 build-matrix 和 geometry-correctness，恢复原 push 运行，缺失时查触发条件 |

## 选择最小重试范围

确认失败任务已结束且仍需验证同一 SHA。单项失败用 `gh run rerun RUN_ID --job JOB_ID`，多项失败用 `gh run rerun RUN_ID --failed`。二选一。重试后检查新的作业列表，尤其是被取消的任务是否真正重新排队。不要同时重跑整条流水线或用空提交刷新队列。反复出现容量不足时错峰重试，记录 GitHub 的关联 ID。禁止把跳过平台当成通过。

## 中途失败后的恢复

1. 没有标签时，查看失败步骤，确认工作流仍针对批准的 SHA。优先重跑原运行的失败作业。
2. 已有标签但没有 Release 时，按[操作手册](release-guide.md)解引用标签。只有目标 SHA 相同才重试发布。目标不一致则停止，不改写已发布标签。
3. Release 已存在时，当前脚本会直接退出，成功状态不代表补齐附件。核对实际资产与校验和。缺失时先确认原始产物和目标版本，再经授权补传并重新下载核验。
4. 已发布版本有代码缺陷时，记录影响与临时回退方法，另发修复版本。避免替换已分发的同名二进制。

案例见 [v1.0.1 发布复盘](retrospective-v1.0.1.md)。
