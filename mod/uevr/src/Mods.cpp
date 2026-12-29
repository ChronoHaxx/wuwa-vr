#include <spdlog/spdlog.h>

#include "Framework.hpp"
#include "utility/WuWaSettingsFile.hpp"

#include "mods/FrameworkConfig.hpp"
#include "mods/VR.hpp"
#include "mods/PluginLoader.hpp"
#include "mods/LuaLoader.hpp"
#include "mods/UObjectHook.hpp"
#include "mods/WindowMode.hpp"
#include "Mods.hpp"

Mods::Mods() {
    m_mods.emplace_back(FrameworkConfig::get());
    m_mods.emplace_back(VR::get());
    m_mods.emplace_back(UObjectHook::get());

    m_mods.emplace_back(PluginLoader::get());
    m_mods.emplace_back(LuaLoader::get());
    m_mods.emplace_back(WindowMode::get());
}

std::optional<std::string> Mods::on_initialize() const {
    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    for (auto& mod : m_mods) {
        spdlog::info("{:s}::on_initialize()", mod->get_name().data());

        if (auto e = mod->on_initialize(); e != std::nullopt) {
            spdlog::info("{:s}::on_initialize() has failed: {:s}", mod->get_name().data(), *e);
            return e;
        }
    }

    return std::nullopt;
}

std::optional<std::string> Mods::on_initialize_d3d_thread() const {
    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    // once here to at least setup the values
    reload_config();

    for (auto& mod : m_mods) {
        spdlog::info("{:s}::on_initialize_d3d_thread()", mod->get_name().data());

        if (auto e = mod->on_initialize_d3d_thread(); e != std::nullopt) {
            spdlog::info("{:s}::on_initialize_d3d_thread() has failed: {:s}", mod->get_name().data(), *e);
            return e;
        }
    }

    reload_config();

    return std::nullopt;
}

void Mods::reload_config(bool set_defaults) const {
    if (!wuwa_settings_file::finish(std::chrono::seconds{set_defaults ? 4 : 1}) && !set_defaults) {
        spdlog::error("Settings not read again: the last change is still waiting to be written");
        return;
    }
    const auto file = wuwa_settings_file::load(Framework::get_persistent_dir("config.txt"), wuwa_settings_file::Backup::use);
    wuwa_settings_file::config_read = file.state != wuwa_settings_file::State::unreadable;
    if (file.from_backup) spdlog::warn("config.txt was empty: settings read from config.txt.bak");
    if (!wuwa_settings_file::config_read) spdlog::error("config.txt cannot be read: defaults for now, and nothing is saved over it");

    utility::Config cfg{};
    for (const auto& [key, value] : file.values) cfg.set(key, value);

    for (auto& mod : m_mods) {
        spdlog::info("{:s}::on_config_load()", mod->get_name().data());
        mod->on_config_load(cfg, set_defaults);
    }
}

void Mods::on_pre_imgui_frame() const {
    for (auto& mod : m_mods) {
        mod->on_pre_imgui_frame();
    }
}

void Mods::on_frame() const {
    for (auto& mod : m_mods) {
        mod->on_frame();
    }
}

void Mods::on_present() const {
    for (auto& mod : m_mods) {
        mod->on_present();
    }
}

void Mods::on_post_frame() const {
    for (auto& mod : m_mods) {
        mod->on_post_frame();
    }
}

void Mods::on_draw_ui() const {
    for (auto& mod : m_mods) {
        mod->on_draw_ui();
    }
}

void Mods::on_device_reset() const {
    for (auto& mod : m_mods) {
        mod->on_device_reset();
    }
}
