#ifndef BOX_CRC_INIT_H
#define BOX_CRC_INIT_H

namespace box::crc {

// preload 模块入口。由 preload.cpp 注册，优先级排在 hide / io / syscall 之后：
//   - hide 必须先装好 read hook，crc 才能挂 read sink；
//   - io 的路径重定向必须已经生效，crc 用裸系统调用绕过它，顺序本身不影响结果。
void preload_init();

}  // namespace box::crc

#endif  // BOX_CRC_INIT_H
