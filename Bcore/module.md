
app        -> Bcore
Bcore      -> box-share, box-client, box-service
box-client -> box-share, box-native -> lib-lsplant
box-service
box-share

插件（plugins/，只 compileOnly 依赖宿主）：
plugin-*   -> box-**