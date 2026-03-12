在解决PackageManager的Native调用签名问题时 我深入阅读了hooks的binder代理部分代码
very fucking code as my life (翻译:精妙的代码)
将接口与底下的IBinder合并在一起不知道怎么想的
java```
IInterface obj 
obj.asIBinder
然后bbox
proxyXXX imp IBinder //<-就是这里 
proxy(xxx,proxyXXX) //<-
proxy了obj为proxyXXX 代码严重混用
一般倒是发现不了 前期方便 但是我处理底层proxyIBinder级别真的要命

```