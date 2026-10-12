#ifndef BOX_HIDE_FAKE_PROP_H
#define BOX_HIDE_FAKE_PROP_H

// 系统属性伪造模块（fake_prop）。
//
// 需求：让 guest 进程读到的 ro.product.* 变成一台“新设备”，但不想改系统。
//
// 做法：inline hook libc 里所有读取属性的入口，读表命中时直接返回伪造值，
// 未命中时透传原函数：
//   __system_property_get            老接口 / 大量 native 库直接调用
//   __system_property_find           API 26+ 的 SystemProperties.get 第一步
//   __system_property_read_callback  API 26+ 的 SystemProperties.get 实际取值
//   __system_property_read           已废弃的读数接口
//   __system_property_serial         命中伪造 prop_info 时返回固定的 serial
//   __system_property_wait           命中伪造 prop_info 时立即返回
//
// 触达范围：
//   - Java 侧 SystemProperties.get / android.os.Build 的静态字段初始化；
//   - native 侧直接调用 __system_property_get 的任意 .so。
//
// 线程安全：表由内部 mutex 保护，install_* 幂等，可在 preload 阶段并发调用。
namespace box::hide {

// 安装属性伪造 hook。幂等；返回成功安装的 hook 数量，0 表示全部失败。
// 若表为空，会先写入内置的默认设备表（samsung / SM-F9560 / q6q）。
int install_fake_prop_hooks();

// 覆盖或新增一条伪造属性（原地更新已有项，保持 prop_info 指针稳定）。
// name/value 为空、超长或表满时返回 false。
bool set_fake_property(const char *name, const char *value);

// 清空整张伪造表。
void clear_fake_properties();

}  // namespace box::hide

#endif  // BOX_HIDE_FAKE_PROP_H
