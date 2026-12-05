#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace HeroAura::ModOrder {

// 当前存档的启用 Mod 列表，顺序与游戏的 applied_ugcs_1_0 一致（索引小 = 先加载）。
struct Result {
    bool ok = false;                    // 特征码命中、布局校验通过、读到列表
    std::uint64_t signature = 0;        // 列表签名，用于检测换存档后重扫
    std::vector<std::wstring> dirs;     // 启用 Mod 的绝对路径，按加载顺序
};

// base = 游戏模块基址。所有游戏内存读都带 SEH，结构校验失败返回 ok=false。
// 存档外（主菜单）applied vector 为空，此时 ok=true 但 dirs 为空。
Result Read(std::uintptr_t base);

// 轻量签名：只读 applied vector 的指针和数量，不解析 installed、不查目录。
// 用于热路径判断「换存档/改 mod 列表」；返回 0 表示读不到或列表为空。
// 特征码地址在首次调用时缓存，之后复用，热路径不做特征码搜索。
std::uint64_t Signature(std::uintptr_t base);

}  // namespace HeroAura::ModOrder
