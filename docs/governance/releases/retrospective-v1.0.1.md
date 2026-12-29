# v1.0.1 发布复盘

2026-12-29 发布。[主提交 0bd0b22](https://github.com/EdgarLQS/fast-gdb/commit/0bd0b22bddb3a4cb290c1ccfba7acb28f39b393f) 汇总了优化分支 44 个提交。附注标签对象为 `609c6654`，解引用后指向该提交。后续 main 前进时仍以标签对应的 SHA 为准。

## 哪些环节需要改进

| 环节 | 观察与处理 | 下一次提前做什么 |
|---|---|---|
| 版本决策 | 候选曾使用 2.0.0，最终确定发行版本 1.0.1，底层仍使用 ABI 2 | 在改写版本文件前分别确认发行编号和 ABI，检查 ExactVersion 与消费者工程 |
| 结果对照 | 全范围矩形曾让 OpenFileGDB 返回无几何的道路记录 | 同时验证纯属性、空间与组合条件，检查完整 FID、顺序及分页 |
| 性能比较 | 默认 ATX 单条命中有小幅波动，开启属性采样和自动选路后收益明显 | 保存默认与可选模式两组数据，首次与热查询分开计时 |
| 构建取消 | [首次 macOS 任务](https://github.com/EdgarLQS/fast-gdb/actions/runs/52424520192/job/162168555261) 无执行步骤，注释显示多次分配托管 Runner 失败，并提示 ARM64 容量紧张 | 先看 Annotations，再查日志。只重跑受影响的任务，保留原 SHA |
| 触发方式 | [main 推送](https://github.com/EdgarLQS/fast-gdb/actions/runs/52424520219) 验证和打包成功，正式发布按条件跳过 | 安排手动发布窗口，预留第二次矩阵构建与机器排队时间 |
| 正式发布 | [运行 #555](https://github.com/EdgarLQS/fast-gdb/actions/runs/52435663025) 的 macOS GDAL 验证被取消，单独重试后通过 | 继续原运行，避免重复派发、创建重复标签或修改平台范围 |

## 验证证据及边界

- [跨平台构建](https://github.com/EdgarLQS/fast-gdb/actions/runs/52424520192) 在重试后通过。Linux 本地 Release 461 项通过，69 项跳过。真实数据 495 次有序结果与分页对照一致。
- [P27 持续读取](../../quality/acceptance/P27-linux-2026-12-29.md) 的四个进程在一小时内完成 517,539 次完整查询。LeakSanitizer 受环境限制，使用 jemalloc 堆对照补充证据，仍需在可用环境复验。冷读只验证 Linux 页缓存。
- [P28 性能对照](../../quality/acceptance/P28-linux-2026-12-29.md) 使用同一工作负载做配对测试。报告记录的是发布前 Linux 验收阶段，正式构建结果以上述 Actions 记录为准。
- [发布作业](https://github.com/EdgarLQS/fast-gdb/actions/runs/52435663025/job/162219085673) 汇集 7 个安装包、生成 SHA256SUMS.txt，并创建 [GitHub Release](https://github.com/EdgarLQS/fast-gdb/releases/tag/v1.0.1)。当次记录没有逐包重新下载验算的证据，后续按[手册](release-guide.md)独立核验。
