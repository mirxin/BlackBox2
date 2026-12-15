# 90-reference — 速查 / 索引

> 本目录是整套 `docs/struct/` 架构文档的**速查区**：不展开实现细节，只回答
> 「代码/文档/术语在哪」「该先读哪一篇」「这个词是什么意思」。
>
> 需要理解机制请看对应分层文档（[00-overview](../00-overview/README.md) /
> [20-java](../20-java/README.md) / [30-native](../30-native/README.md)），
> 需要根因、踩坑与变更历史请看仓库根 [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)。

---

## 目录导航

| 文档 | 主题 | 何时查 |
|---|---|---|
| [01-directory-map.md](./01-directory-map.md) | 完整目录地图 + 源码规模表 + Gradle 模块→源码→产物表 + 产物/历史副本忽略清单 | 想定位「某个目录/模块是干什么的」「哪些目录是噪音别去 grep」 |
| [02-glossary.md](./02-glossary.md) | 全项目术语表（进程与角色 / Java Hook / Native 机制 / link 通道 / 插件 / 构建），按主题分组 | 读源码撞见 `BinderMethodHook`、`NativeCalls`、`Hook::Slot`、`SO_PEERCRED`、`force_inline` 等不认识的词 |
| [03-doc-index.md](./03-doc-index.md) | 一张可查表：本套 `docs/struct/` 全系列 + 仓库既有设计文档 + 分角色阅读路径建议 | 想找「讲某主题的那篇文档」或给新人排阅读顺序 |

---

## 定位

- **速查，不是教程**：本目录只做索引与名词解释，机制说明在分层文档里。
- **索引对象有两类**：① 本套 `docs/struct/`（新建的架构分层文档）；
  ② 仓库里早已有之的 `doc/`、`docs/link.md`、`Bcore/module.md`、`AGENTS_MEMORY.md` 等。
  两者在 [03-doc-index.md](./03-doc-index.md) 里统一编成一张表。
- **术语以源码为准**：[02-glossary.md](./02-glossary.md) 里每个词都给出「首次出现/相关文件」，
  便于按符号 grep 复核；不臆造不存在的类/方法。

---

## 相关链接

- 全局导航：[docs/struct/README.md](../README.md)
- 逐模块代码地图：[10-modules/README.md](../10-modules/README.md)
- 深层知识库（§1 路径表 / §7 参考资料 / §8 变更记录）：[`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)
