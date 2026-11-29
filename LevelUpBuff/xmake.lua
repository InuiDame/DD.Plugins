includes("../xmake/plugin.lua")

target("level_up_buff")
    add_rules("dd.plugin")
    set_version("1.0.0")
    -- 独立 DLL MOD，部署到 mods\LevelUpBuff，由加载器 GUI 勾选启用。
    -- 本机 DDPath 常驻用户级环境变量；只有 DD_DEPLOY=1 才允许写游戏目录，
    -- 否则普通 xmake build 会静默把 DLL 塞进真实安装（工程铁律）。
    if os.getenv("DD_DEPLOY") == "1" then
        set_values("dd.mod", "LevelUpBuff")
    end

    set_pcxxheader("src/PCH.h")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")

    -- 只补缺失的 MOD 元数据与 cfg 模板，不覆盖玩家改过的内容
    after_build(function (target)
        local game = os.getenv("DDPath")
        if os.getenv("DD_DEPLOY") ~= "1" or not game or game == "" then return end
        local mod = target:values("dd.mod")
        local dir = path.join(game, "mods", mod)
        local src = path.join(os.scriptdir(), "mod", "project.xml")
        local dst = path.join(dir, "project.xml")
        if os.isfile(src) and not os.isfile(dst) then
            os.cp(src, dst)
            cprint("${bright green}deployed${clear} project.xml -> %s", dir)
        end
        if os.isfile(dst) then
            local content = io.readfile(dst)
            if content then
                local fixed = content:gsub("<ModDataPath>.-</ModDataPath>",
                    "<ModDataPath>" .. dir:gsub("\\", "/") .. "/</ModDataPath>")
                if fixed ~= content then io.writefile(dst, fixed) end
            end
        end
        -- cfg 模板放到 DDModLoader\cfg，首次生成不覆盖
        local cfgdir = path.join(game, "DDModLoader", "cfg")
        local cfgsrc = path.join(os.scriptdir(), "mod", "LevelUpBuff.cfg")
        local cfgdst = path.join(cfgdir, "LevelUpBuff.cfg")
        if os.isfile(cfgsrc) and not os.isfile(cfgdst) then
            os.mkdir(cfgdir)
            os.cp(cfgsrc, cfgdst)
            cprint("${bright green}deployed${clear} LevelUpBuff.cfg -> %s", cfgdir)
        end
    end)
target_end()

-- 离线单测：xmake build level_up_buff_test && build/windows/x64/releasedbg/level_up_buff_test.exe
target("level_up_buff_test")
    set_kind("binary")
    set_default(false)
    set_group("LevelUpBuff/tools")
    set_languages("c++23")
    set_runtimes(is_mode("debug") and "MTd" or "MT")
    set_exceptions("cxx")
    set_warnings("all")

    add_includedirs("src")
    set_pcxxheader("tools/TestPCH.h")

    add_files("tools/test_rules.cpp", "src/Rules.cpp")
    add_headerfiles("src/Rules.h", "tools/TestPCH.h")

    add_cxflags(
        "/utf-8", "/permissive-", "/Zc:__cplusplus", "/Zc:preprocessor",
        "/Zc:alignedNew", "/Zc:auto", "/Zc:externConstexpr", "/Zc:forScope",
        "/Zc:hiddenFriend", "/Zc:implicitNoexcept", "/Zc:lambda",
        "/Zc:noexceptTypes", "/Zc:referenceBinding", "/Zc:rvalueCast",
        "/Zc:sizedDealloc", "/Zc:strictStrings", "/Zc:ternary",
        "/Zc:threadSafeInit", "/Zc:wchar_t", "/wd4200",
        { tools = "cl" })
target_end()
