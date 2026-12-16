# Fusion MCP

- Codex 全局配置中的 `fusion360` 指向 Autodesk Fusion 内置的本地 MCP（`http://127.0.0.1:27182/mcp`）。使用时保持 Fusion 桌面端运行，并在「首选项 → 常规 → API」启用 Fusion MCP 服务器。
- 这台 Mac 有多个 Fusion 安装副本，使用 bundle ID 定位窗口会出现歧义。需要操作设置时，先确认正在运行的 Fusion 进程使用的应用路径，再用该路径选中窗口。
- 2026-12-16 已在新启动的 Codex 会话中发现 4 个 Fusion 工具，并通过 `fusion_mcp_read` 成功列出当前打开的文档。
