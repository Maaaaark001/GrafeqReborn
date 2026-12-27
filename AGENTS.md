# GrafeqReborn 项目工程要求

除全局 `~/.dsh/AGENTS.md` 外，本项目工作还必须遵守以下约定。

## GitHub 下载：先测速，慢则走镜像

- 从 GitHub 下载 release 资产或大文件时，不得无条件反复直连。先探测速度：
  用 `curl -IL --max-time 10 <url>` 检查可用性，再用 `curl -r 0-1048575` 采样
  前 1 MiB 估算吞吐。
- 如果 10 秒内没有稳定进度、预计总耗时超过 30 秒或吞吐明显偏低，立即切换
  到镜像站，而不是继续等待或重复直连。可用的 GitHub 加速前缀示例：
  `https://ghproxy.net/https://github.com/...`、
  `https://ghfast.top/https://github.com/...`、
  `https://gh-proxy.com/https://github.com/...`、
  `https://ghproxy.cc/https://github.com/...`。镜像可用性会变化，使用前应探测，
  不要写死单一镜像。
- 大文件下载必须使用后台任务或足够大的外层超时；不要在默认 120 秒的工具
  调用里反复重试同一个直连下载。
- 下载时写入唯一文件名的临时文件（如 `.part`）；未完整下载前不得当作成功，
  不得覆盖已经存在的完整文件。
- 无论直连还是镜像，完成后都必须核对 GitHub API 的 release 资产元数据：
  `size` 与 `digest`（通常为 `sha256:...`），或仓库中已知的 SHA-256。没有
  可核对的摘要不得宣称验证完成。
- 验证 GitHub release 时优先用 API 元数据（`releases/tags/...` 或
  `releases/assets/{id}`）；只有在需要检查归档内容时才下载整包，下载后仍要
  校验大小和 SHA-256。

## 发布、版本和 release/

- 只有用户明确要求时才 push `main`、更新 tag 或创建/更新 GitHub Release。
- 发布前 `release/` 必须是当前提交的新构建（
  `cmake --build build-dll --target dist -j 8`），并核对
  `release/BUILD-INFO.txt` 中的版本号与 `source:` 提交哈希。
- 版本号必须同步更新 `CMakeLists.txt`、`native/app.rc` 和 `CHANGELOG.md`。
- 用户说“替代发布到 vX”时：不新建版本号、标签或 release；保持 vX 的标签、
  名称和资产文件名，原地替换资产与发布说明。如果必须移动已发布的 tag，使用
  显式 `--force-with-lease`，并在结果中说明。
- 替换 release 资产前先把旧 ZIP 改名保留（例如 `.previous.zip`）；新资产上传
  并校验通过后，替代才完成。
- 本地文件只能通过 `recycle` 删除，不得永久删除。

## 渲染正确性与性能

- 像素状态必须诚实：proven true/false 与 uncertain 严格区分，未证明的像素
  绝不能标成 resolved。
- 修复显示异常先追数学或算法根因，不靠提高采样率掩盖问题；保持原关系在
  其定义域上的等价性。
- 等式关系曲线与填充关系遵循各自的覆盖语义；性能优化不得降低最终
  Complete/导出路径的精度。
- 渐进预览必须持续发布可见帧，不能长时间只给最终结果；未完成或失败时不得
  假装完成。测试要覆盖用户报告的具体视图。
- 报告速度时应给出真实 CLI/用户视口下的覆盖率和耗时，并如实说明剩余的
  uncertain 像素，不夸大结果。

## 构建与验证

- 使用 MSYS2 UCRT64 工具链；配置 `cmake -S . -B build-dll`，构建
  `cmake --build build-dll --target dist -j 8`。
- 完整验证：`ctest --test-dir build-dll --output-on-failure`；渲染正确性还应
  运行 `tools/check_soundness.py` 和对应的极坐标/渐进专项检查。
- 不手工修改生成物；`release/` 通过 CMake 的 `dist` 目标更新。
