/*
 garlic-player: SMIL Player for Digital Signage
 Copyright (C) 2026 Nikolaos Sagiadinos <garlic@saghiadinos.de>
 This file is part of the GarlicSignage source code

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU Affero General Public License, version 3,
 as published by the Free Software Foundation.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Affero General Public License for more details.

 You should have received a copy of the GNU Affero General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
#ifndef GARLIC_CORE_CONFIGURATION_CONFIGURATION_HPP
#define GARLIC_CORE_CONFIGURATION_CONFIGURATION_HPP

#include "common/clock.hpp"
#include "common/file_system.hpp"
#include "configuration/ini_file.hpp"
#include "httpd/httpd_settings.hpp"

#include <array>
#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace garlic::core::configuration
{
    inline constexpr std::string_view standby_none      = "no_standby";
    inline constexpr std::string_view standby_partially = "partially";
    inline constexpr std::string_view standby_deep      = "deep";

    /// A setting as a prop (configuration.xml, userPref of the REST API) and its ini key
    struct PropKey
    {
        std::string_view prop;
        std::string_view key;
    };

    /**
     * The props of garlic-lib (XMLConfiguration::parse) and their ini keys. Several props may give the same key; the
     * first one of a key is its name in an export (the one of IAdea where there is one).
     */
    inline constexpr std::array<PropKey, 18> prop_keys = {{
        {"info.playerName", "player_name"},
        {"content.serverUrl", "index_uri"},
        {"display.brightness", "display/brightness"},
        {"brightness", "display/brightness"},
        {"hardware.videoOut.0.rotation", "display/rotation"},
        {"hardware.audioOut.0.masterSoundLevel", "audio/volume"},
        {"audio.soundlevel", "audio/volume"},
        {"volume", "audio/volume"},
        {"time.tzDescription", "time/tzDescription"},
        {"time.tzCode", "time/tzCode"},
        {"time.autoUpdate.protocol", "time/protocol"},
        {"time.autoUpdate.server", "time/server"},
        {"task.scheduledReboot.days", "schedule/reboot_days"},
        {"schedule.reboot.days", "schedule/reboot_days"},
        {"task.scheduledReboot.time", "schedule/reboot_time"},
        {"schedule.reboot.time", "schedule/reboot_time"},
        {"standby_mode", "standby_mode"},
        {"video.maxVideos", "video/max_videos"},
    }};

    using Props = std::vector<std::pair<std::string, std::string>>;

    /**
     * Configuration of the player, stored in garlic-player.ini (compatible with the QSettings files of garlic-lib).
     *
     * The frontend passes the path of the ini file and the platform paths (cache, logs). Every change is written to
     * the file immediately; errors are kept in lastError() and never stop the player.
     */
    class Configuration
    {
        public:
            Configuration(common::FileSystem &fs, const common::Clock &clock, std::string ini_path);

            /**
             * Reads the ini file. A missing file is no error. Creates uuid and player name if they are missing; the
             * uuid is uuid_seed if given (e.g. of the launcher), otherwise a new one. A stored uuid is never replaced.
             */
            std::expected<void, std::string> load(std::string_view uuid_seed = {});

            // --- any key, e.g. "audio/volume", "time/server"
            std::string value(std::string_view key) const;
            void        setValue(std::string key, std::string value);

            // --- identity
            std::string uuid() const { return value("uuid"); }
            std::string playerName() const { return value("player_name"); }
            void        setPlayerName(std::string name) { setValue("player_name", std::move(name)); }

            // --- SMIL index
            std::string indexUri() const { return value("index_uri"); }
            void        setIndexUri(std::string uri) { setValue("index_uri", std::move(uri)); }

            /// URI from the command line wins over the stored one and is stored.
            void determineIndexUri(std::string_view command_line_uri);

            /// Directory of the index: "https://domain.tld/path/" or "/path/to/".
            std::string indexPath() const;

            /// Checks an index URI as given by the user. Returns the URI to use (file:// is removed) or the error text.
            static std::expected<std::string, std::string> validateIndexUri(std::string_view uri);

            std::string lastPlayedIndexPath() const { return value("last_played_index_path"); }
            void setLastPlayedIndexPath(std::string path) { setValue("last_played_index_path", std::move(path)); }

            // --- operation
            std::string standbyMode() const { return value("standby_mode"); }
            void        setStandbyMode(std::string mode) { setValue("standby_mode", std::move(mode)); }
            std::string rebootDays() const { return value("schedule/reboot_days"); }
            void        setRebootDays(std::string days) { setValue("schedule/reboot_days", std::move(days)); }
            std::string rebootTime() const { return value("schedule/reboot_time"); }
            void        setRebootTime(std::string time) { setValue("schedule/reboot_time", std::move(time)); }

            /// Videos that may play at the same time, 0 = no limit; the default of the frontend where not set or no number
            std::size_t maxVideos(std::size_t fallback) const;

            /// Props as of a configuration.xml into their ini keys (prop_keys), in their order; unknown ones are left out
            void applyProps(const Props &props);

            /// Every setting of prop_keys under its first prop, with its value ("" where not set)
            Props exportProps() const;

            /// Token for the REST API. Valid for one day, a new one is created after it expired.
            std::string determineApiAccessToken(std::string_view username, std::string_view password);
            std::string apiAccessToken() const { return value("api_access_token"); }

            // --- settings of the modules
            /// HTTP server from the group [httpd]; defaults for missing keys, upload_dir is the cache directory.
            httpd::HttpdSettings httpd() const;

            // --- given by the frontend, not stored
            void               setVersion(std::string v) { app_version = std::move(v); }
            const std::string &version() const noexcept { return app_version; }
            /// "philips-FB01.09": the launcher behind the version in the user agent only, like garlic-lib
            void               setLauncher(std::string l) { launcher = std::move(l); }
            void               setCacheDir(std::string dir) { cache_dir = std::move(dir); }
            void               setLogDir(std::string dir) { log_dir = std::move(dir); }
            const std::string &cacheDir() const noexcept { return cache_dir; }
            const std::string &logDir() const noexcept { return log_dir; }

            /// "linux", "windows", "macOS", "android", "iOS", "wasm", "esp32", …
            static std::string_view os();

            /// A new random UUID (version 4), e.g. for unique upload names of the reports.
            static std::string createUuid();

            /// "GAPI/1.0 (UUID:…; NAME:…) garlic-linux/1.2.3 (MODEL:Garlic)", with a launcher
            /// "garlic-android/1.2.3Lphilips-FB01.09": garlic-hub takes the build number before the L
            std::string userAgent() const;

            const std::string &lastError() const noexcept { return last_error; }

        private:
            void save();

            common::FileSystem  &fs;
            const common::Clock &clock;
            std::string          ini_path;
            IniFile              ini;
            std::string          app_version;
            std::string          launcher;
            std::string          cache_dir;
            std::string          log_dir;
            std::string          last_error;
    };
}

#endif // GARLIC_CORE_CONFIGURATION_CONFIGURATION_HPP
