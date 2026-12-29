# fast-gdb 发布操作手册

维护者从[检查清单](checklist.md)复制一份记录，跟踪同一个候选提交。当前行为以 [release.yml](../../../.github/workflows/release.yml) 为准。以下命令在仓库根目录的 Bash 中执行，远端操作使用已登录并有相应权限的 GitHub CLI。

## 1. 准备候选

1. 确认要交付的功能和不兼容变动。按[版本策略](version-policy.md)确定发行版本与 ABI，复制[说明模板](release-template.md)并填写实测数据。私有数据、查询清单及原始日志留在仓库外。
2. 在干净构建目录跑单测与安装消费测试。数据查询改动按[真实数据验收](../../../tools/acceptance/README.md)核对完整 FID、分页及性能。记录跳过项、原因和替代证据。
3. 使用 Python 3.9+ 和 Git 运行以下只读检查。任一命令失败时先处理报告中的路径。脚本不调用 GitHub。

```bash
python3 tools/release/check_version.py
python3 tools/release/check_docs.py --strict
git diff --check
git diff --cached --check
```

版本检查覆盖当前格式的项目、工作流、发布说明、索引、示例和消费工程。文档检查覆盖受 Git 管理和未忽略的新 Markdown 文件，跳过 dist-* 产物和代码围栏，检查普通内联与引用式本地文件路径。默认对历史证据、归档和早期设计的坏链告警，严格模式将其视为错误。外部 URL、页内锚点和复杂嵌套 Markdown 仍需人工核对。

## 2. 合入并锁定提交

候选 PR 的必要检查通过后按仓库约定合入。需要单次合入时使用 Squash and merge，提交正文说明功能、风险和验证范围。直接提交 main 时同样要核对推送后的 SHA。以下变量在同一终端中使用。

```bash
set -euo pipefail
repo=EdgarLQS/fast-gdb
git fetch origin main
sha=$(git rev-parse origin/main)
tag="v$(git show "$sha:VERSION" | tr -d '\r\n')"
printf '%s %s\n' "$tag" "$sha"
git ls-remote --tags origin "refs/tags/$tag" "refs/tags/$tag^{}"
gh run list -R "$repo" --branch main --commit "$sha" --event push \
  --json workflowName,databaseId,status,conclusion,url
```

确认输出是批准发布的提交。首次发布时远端不应已有该标签，已有标签见[恢复步骤](troubleshooting.md)。在 GitHub 上检查同名 Release 和草稿，避免重复发布。后续不要用另一个提交的成功结果替代。

| 事件 | 会执行什么 | 如何判断 |
|---|---|---|
| PR 或 main 推送 | Linux 与 Windows 验证、GDAL 矩阵和打包 | publish 跳过符合预期 |
| main 手动触发 | 三平台验证、打包、创建标签并发布 | publish 必须成功 |
| 非 main 手动触发 | 不满足 publish 条件 | 不能作为正式发布 |

开发分支可批量推送，按分支头验收 Linux x64、Linux single-shared、Windows x64 和已触发的 adaptive-reader。自动推送和 PR 不调度 macOS。需要提前核查 macOS 时，在 Actions 手动运行 build-matrix，选择对应分支。发布前在候选 SHA 上手动运行 build-matrix 和 geometry-correctness，确认三平台通过。Unified 路由、Reader 边界和 POSIX 空间回归也可手动补跑。不要用 main 上的 release 手动运行做预检，它会尝试发布。

正式发布的 release 手动运行必须通过 macOS Unified、linear 和 unified 两个包及其消费者验证。自动预检只生成五个 Linux 和 Windows 包，正式发布仍需七个包。

发布作业会查同一 SHA 的 main 推送记录，要求 build-matrix 和 geometry-correctness 成功。缺少 push 记录时，单独手动运行同名工作流无法替代。其余门禁按检查清单核对。

## 3. 正式发布

仅在获得发布授权并完成前述检查后执行。进入 [Actions → release](https://github.com/EdgarLQS/fast-gdb/actions/workflows/release.yml)，选择 Run workflow、main，再确认一次。也可用下面命令，两个入口选一个。

```bash
test "$(git ls-remote origin refs/heads/main | cut -f1)" = "$sha"
gh workflow run release.yml --ref main -R "$repo"
gh run list -R "$repo" --workflow release.yml --event workflow_dispatch \
  --commit "$sha" --json databaseId,headSha,status,conclusion,url
```

记录新运行 ID。列表可能延迟刷新，只重查列表。若实际 SHA 与候选不一致，立即停止该次发布并确认变动。用 `gh run watch RUN_ID --exit-status -R "$repo"` 跟踪，替换 RUN_ID。工作流负责创建附注标签、上传文件和使用仓库版本说明，不需要先推标签。排队或取消时按[故障手册](troubleshooting.md)处理。

## 4. 核验交付

确认标签解引用值等于候选 SHA，Release 已公开且版本说明正确。当前预期 Linux x64 的 linear、hybrid、unified，Windows x64 和 macOS 各有 linear、unified。共 7 个安装包加 1 个校验文件，GitHub 自动生成的源码归档单独计算。

```bash
test "$(git ls-remote origin "refs/tags/$tag^{}" | cut -f1)" = "$sha"
gh release view "$tag" -R "$repo" --json tagName,isDraft,isPrerelease,url,assets
out=$(mktemp -d)
gh release download "$tag" -R "$repo" --dir "$out"
(
  cd "$out"
  version=${tag#v}
  printf '%s\n' fast-gdb-"$version"-{linux-x64-{linear,hybrid,unified},macos-{linear,unified}}.tar.gz \
    fast-gdb-"$version"-windows-x64-{linear,unified}.zip | sort > expected
  awk '{print $2}' SHA256SUMS.txt | sort | diff -u expected -
  if command -v sha256sum >/dev/null; then
    sha256sum -c SHA256SUMS.txt
  else
    shasum -a 256 -c SHA256SUMS.txt
  fi
)
```

逐个确认校验为 OK。记录实际安装测试、发布链接和校验结果，区分工作流生成校验文件与维护者下载后独立验算。完成后再决定是否保留开发分支。
