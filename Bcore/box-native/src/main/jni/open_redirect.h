#ifndef OPEN_REDIRECT_H
#define OPEN_REDIRECT_H

// 初始化文件操作重定向Hook
void init_file_redirect_hooks();

// 外部重定向函数声明 - 由调用者实现
// 返回重定向后的路径字符串，如果不需要重定向则返回原路径
// 注意：返回的字符串需要动态分配，调用者负责释放
// const char* redirectPathString(const char* ori_path);


#endif // OPEN_REDIRECT_H