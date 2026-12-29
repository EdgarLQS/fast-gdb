# P34–P37 WHERE 执行与内存

沿用 [P31–P33](P31-P33-reader.md) 的原生 Reader。使用 Layer 或 QueryEngine 的 open_forward_cursor，kind 设为 WhereClause。原有 query、open_cursor 和 Unified 的默认路径保持不变。

## P34 延迟物化

打开时编译表达式并验证投影。next 只对谓词字段建立临时引用，遇到不适合裁剪的行布局时回退到完整字段引用。按命中顺序跳过 offset，仅为实际返回的行构造输出属性与可选几何。过滤字段不必包含在输出投影内。输出行仍会再次定位，不保留任何跨回调的行指针。

前向 WHERE 不支持 move_to。普通流式路径不保存全部命中，matched_fids 为空。若 max_result_features 可能被突破，先走已有有界查询，确保超限前不交付数据。读取期间可能发生取消或源行错误，遍历后检查 cursor.error()。标量版本逐行建立扫描状态，主要用于建立对照基线。
