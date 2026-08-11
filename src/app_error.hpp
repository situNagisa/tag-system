#pragma once
// 应用层的用户可见错误：抛出去的 what() 直接进 HTTP 响应的 error 字段、直接
// 上 toast，所以消息一律写成给人看的中文话。
//
// （原来住在 tasks.hpp 里；v2.14 删掉「程序任务」这个概念后独立成文件。）
#include <stdexcept>

namespace app {

struct app_error : ::std::runtime_error {
	using runtime_error::runtime_error;
};

}  // namespace app
