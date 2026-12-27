#define G_SETTINGS_ENABLE_BACKEND
#include "linux.hpp"
#include <gio/gsettingsbackend.h>
#include <clashy/network.hpp>
#include <nlohmann/json.hpp>
#include <sstream>

namespace clashy {
namespace {
using Values = nlohmann::json;

string desktop() {
    string names = g_getenv("XDG_CURRENT_DESKTOP") ? g_getenv("XDG_CURRENT_DESKTOP") : "";
    std::istringstream list(names);
    for (string item; std::getline(list,item,':');) {
        if (!g_ascii_strcasecmp(item.c_str(),"KDE")) return "KDE";
        if (!g_ascii_strcasecmp(item.c_str(),"GNOME")) return "GNOME";
    }
    return {};
}

struct Endpoint {
    string host;
    int port;
    string kde(string const& scheme) const {
        if (!port) return {};
        auto name = host.contains(':') ? "[" + host + "]" : host;
        return scheme + "://" + name + " " + std::to_string(port);
    }
};

struct Gnome {
    Ref<GSettings> root;
    std::map<string,Ref<GSettings>> groups;

    Gnome() {
        if (G_OBJECT_TYPE_NAME(g_settings_backend_get_default()) != "DConfSettingsBackend"sv)
            throw runtime_error("GNOME proxy control requires the dconf settings backend.");
        auto* source = g_settings_schema_source_get_default();
        auto schema = source ? g_settings_schema_source_lookup(source,"org.gnome.system.proxy",true) : nullptr;
        if (!schema) throw runtime_error("The GNOME proxy schema is missing.");
        root.reset(g_settings_new_full(schema,nullptr,nullptr));
        g_settings_schema_unref(schema);
        g_settings_delay(root.get());
        for (auto name : {"http","https","ftp","socks"})
            groups[name].reset(g_settings_get_child(root.get(),name));
    }

    static Values desired(CoreStatus const& status, wstring const& bypass) {
        Values result = Values::object();
        auto set = [&](string const& key, GVariant* value) {
            g_variant_ref_sink(value);
            result[key] = take(g_variant_print(value,true));
            g_variant_unref(value);
        };
        set("mode",g_variant_new_string("manual"));
        set("use-same-proxy",g_variant_new_boolean(false));
        set("http/enabled",g_variant_new_boolean(status.ports.http != 0));
        set("http/use-authentication",g_variant_new_boolean(false));
        for (string group : {"http","https","socks","ftp"}) {
            auto port = group == "socks" ? status.ports.socks : group == "ftp" ? 0 : status.ports.http;
            set(group + "/host",g_variant_new_string(port ? utf8(status.host).c_str() : ""));
            if (port) set(group + "/port",g_variant_new_int32(port));
            else result[group + "/port"] = nullptr;
        }
        GVariantBuilder entries;
        g_variant_builder_init(&entries,G_VARIANT_TYPE("as"));
        for (auto const& name : network_list(bypass)) {
            auto pattern = utf8(name);
            if (pattern.starts_with("*.")) pattern.erase(0,1);
            g_variant_builder_add(&entries,"s",pattern.c_str());
        }
        set("ignore-hosts",g_variant_builder_end(&entries));
        return result;
    }

    auto setting(string const& name) {
        auto pos = name.find('/');
        auto key = name.substr(pos+1);
        return std::pair{pos == name.npos ? root.get() : groups.at(name.substr(0,pos)).get(),key};
    }
    Values read(Values const& keys) {
        auto result = Values::object();
        for (auto const& [name,_] : keys.items()) {
            auto [group,key] = setting(name);
            auto value = g_settings_get_user_value(group,key.c_str());
            if (!value) result[name] = nullptr;
            else {
                result[name] = take(g_variant_print(value,true));
                g_variant_unref(value);
            }
        }
        return result;
    }

    void write(Values const& before, Values const& target) {
        if (read(before) != before) throw runtime_error("GNOME proxy settings changed during the operation.");
        for (auto const& [name,value] : target.items()) {
            if (before.at(name) == value) continue;
            auto [group,key] = setting(name);
            if (!g_settings_is_writable(group,key.c_str())) throw runtime_error("GNOME proxy settings are locked.");
            if (value.is_null()) g_settings_reset(group,key.c_str());
            else {
                Error e;
                auto variant = g_variant_parse(nullptr,value.get_ref<string const&>().c_str(),nullptr,nullptr,e);
                e.check();
                bool ok = g_settings_set_value(group,key.c_str(),variant);
                g_variant_unref(variant);
                if (!ok) throw runtime_error("GNOME rejected the proxy settings.");
            }
        }
        g_settings_apply(root.get());
        g_settings_sync();
        if (read(target) != target) throw runtime_error("Could not verify the GNOME proxy settings.");
    }
};

struct Plasma {
    fs::path file = fs::path(g_get_user_config_dir()) / "kioslaverc";
    Ref<GFile> location{g_file_new_for_path(file.c_str())};
    string original, etag;
    std::map<string,size_t> lines;
    std::vector<string> contents;
    size_t end{};
    bool found{}, exists{};

    static Values desired(CoreStatus const& status, wstring const& bypass) {
        Endpoint http{utf8(status.host),status.ports.http}, socks{utf8(status.host),status.ports.socks};
        string skip;
        for (auto const& name : network_list(bypass)) {
            if (!skip.empty()) skip += ',';
            skip += utf8(name);
        }
        return {{"ProxyType","1"},{"httpProxy",http.kde("http")},{"httpsProxy",http.kde("http")},
                {"socksProxy",socks.kde("socks")},{"ftpProxy",""},{"NoProxyFor",skip},
                {"ReversedException","false"}};
    }

    static string trim(string const& s) {
        auto i=s.find_first_not_of(" \t\r\n");
        return i==s.npos ? "" : s.substr(i,s.find_last_not_of(" \t\r\n")-i+1);
    }

    explicit Plasma() {
        for (auto dirs = g_get_system_config_dirs(); *dirs; ++dirs) {
            auto path = fs::path(*dirs) / "kioslaverc";
            if (!fs::exists(path) || path == file) continue;
            auto rules = read_file(path);
            if (rules.contains("[$i]"))
                throw runtime_error("Plasma proxy settings are managed by the system.");
        }
        if (fs::is_symlink(file)) throw runtime_error("Cannot safely modify a linked kioslaverc.");
        exists = fs::exists(file);
        if (!exists) return;
        Error e;
        char *bytes{}, *tag{};
        gsize size{};
        g_file_load_contents(location.get(),nullptr,&bytes,&size,&tag,e);
        e.check();
        original = take(bytes);
        etag = take(tag);
        if (size != original.size() || etag.empty() || original.contains("[$i]"))
            throw runtime_error("Plasma settings are locked or the format is unsupported.");
        bool inside = false;
        for (size_t offset=0; offset<original.size();) {
            auto newline = original.find('\n',offset);
            auto length = newline == original.npos ? original.size()-offset : newline+1-offset;
            contents.push_back(original.substr(offset,length));
            offset += length;
            auto line = trim(contents.back());
            if (line.starts_with("[")) {
                if (inside) end = contents.size()-1;
                inside = line == "[Proxy Settings]";
                if ((inside && found) || (!inside && line.starts_with("[Proxy Settings")))
                    throw runtime_error("Ambiguous Plasma proxy settings.");
                found |= inside;
            } else if (inside && !line.empty() && line.front()!='#' && line.front()!=';') {
                auto pos = line.find('=');
                auto key = trim(line.substr(0,pos));
                if (pos==line.npos || key.find_first_of("[\\]")!=string::npos ||
                    !lines.emplace(key,contents.size()-1).second)
                    throw runtime_error("Unsupported or duplicate Plasma proxy entry.");
            }
        }
        if (inside || !found) end = contents.size();
    }

    Values read(Values const& keys) const {
        auto result = Values::object();
        for (auto const& [key,_] : keys.items()) {
            auto it=lines.find(key);
            if (it == lines.end()) result[key] = nullptr;
            else {
                auto const& line = contents[it->second];
                result[key] = trim(line.substr(line.find('=')+1));
            }
        }
        return result;
    }

    void write(Values const& before, Values const& target) {
        if (read(before)!=before) throw runtime_error("Plasma proxy settings have changed.");
        string append;
        for (auto const& [key,value] : target.items()) {
            if (value == before.at(key)) continue;
            auto row = value.is_null() ? "" : key + "=" + value.get<string>() + "\n";
            if (auto it=lines.find(key); it!=lines.end()) contents[it->second]=row;
            else append += row;
        }
        string text;
        for (size_t i=0; i<=contents.size(); ++i) {
            if (i==end && !append.empty()) {
                if (!text.empty() && text.back()!='\n') text+='\n';
                if (!found) text += "[Proxy Settings]\n";
                text += append;
            }
            if (i<contents.size()) text += contents[i];
        }
        if (original == text) return;
        Error e;
        if (exists) {
            g_file_replace_contents(location.get(),text.data(),text.size(),etag.c_str(),false,
                G_FILE_CREATE_NONE,nullptr,nullptr,e);
        } else {
            fs::create_directories(file.parent_path());
            Ref<GFileOutputStream> out(g_file_create(location.get(),G_FILE_CREATE_PRIVATE,nullptr,e));
            e.check();
            g_output_stream_write_all(G_OUTPUT_STREAM(out.get()),text.data(),text.size(),nullptr,nullptr,e);
            e.check();
            g_output_stream_close(G_OUTPUT_STREAM(out.get()),nullptr,e);
        }
        e.check();
        if (Plasma{}.read(target)!=target) throw runtime_error("Could not verify Plasma proxy settings.");
        Ref<GDBusConnection> bus(g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,e));
        e.check();
        g_dbus_connection_emit_signal(bus.get(),nullptr,"/KIO/Scheduler","org.kde.KIO.Scheduler",
            "reparseSlaveConfiguration",g_variant_new("(s)",""),e);
        e.check();
    }
};

void use_desktop(string const& name, auto work) {
    if (name == "KDE") work(Plasma{});
    else if (name == "GNOME") work(Gnome{});
    else throw runtime_error("System proxy support requires a KDE Plasma or GNOME session.");
}
}

bool desktop_supported() { return !desktop().empty(); }

ProxyRoute subscription_proxy(bool https) {
    ProxyRoute route;
    auto bypass = [&](string entry) {
        if (entry.starts_with("*.")) entry.erase(0,1);
        if (!route.bypass.empty()) route.bypass += ',';
        route.bypass += entry;
    };
    try {
        auto name = desktop();
        if (name == "GNOME") {
            Gnome prefs;
            if (take(g_settings_get_string(prefs.root.get(),"mode")) != "manual") return {};
            for (auto group : {https ? "https" : "http","socks"}) {
                auto settings = prefs.groups.at(group).get();
                auto host = take(g_settings_get_string(settings,"host"));
                int port = g_settings_get_int(settings,"port");
                if (host.empty() || !port) continue;
                if (host.contains(':') && !host.starts_with('[')) host = "["+host+"]";
                route.address = std::format("{}://{}:{}",group == "socks"sv ? "socks5h" : "http",host,port);
                break;
            }
            auto list = g_settings_get_strv(prefs.root.get(),"ignore-hosts");
            for (auto p = list; *p; ++p) bypass(*p);
            g_strfreev(list);
        } else if (name == "KDE") {
            auto keys = Plasma::desired({},{});
            auto settings = Plasma{}.read(keys);
            if (settings["ProxyType"] != "1" || settings["ReversedException"] == "true") return {};
            for (auto key : {https ? "httpsProxy" : "httpProxy","socksProxy"}) {
                auto& field = settings.at(key);
                if (!field.is_string()) continue;
                auto address = field.get<string>();
                if (address.empty()) continue;
                if (auto space = address.rfind(' '); space != address.npos) address[space] = ':';
                if (address.starts_with("socks://")) address.replace(0,5,"socks5h");
                route.address = std::move(address);
                break;
            }
            if (settings["NoProxyFor"].is_string())
                for (auto& host : network_list(wide(settings["NoProxyFor"].get<string>()))) bypass(utf8(host));
        }
    } catch (std::exception const&) {
        // A desktop without readable proxy settings can still use libcurl's defaults.
        return {};
    }
    return route;
}

wstring bypass_patterns(wstring const& text) {
    auto entries = network_list(text);
    if (entries.size()>256) throw runtime_error("Enter at most 256 proxy bypasses.");
    for (auto const& item : entries) {
        if (item.size()>253 || item.find_first_of(L" \t=\\[]$#")!=item.npos)
            throw runtime_error("Invalid proxy bypass entry.");
        if (item.contains(L'/')) static_cast<void>(Prefix(utf8(item)));
    }
    return text;
}

void SystemProxy::enable(CoreStatus const& status, wstring const& bypass) {
    bypass_patterns(bypass);
    auto name = desktop();
    use_desktop(name,[&](auto adapter) {
        auto desired = adapter.desired(status,bypass);
        auto current = adapter.read(desired);
        auto original = current;
        auto previous = active() ? read_file(file) : "";
        if (!previous.empty()) {
            auto backup = Values::parse(previous);
            if (backup.at("desktop")!=name || backup.at("applied")!=current)
                throw runtime_error("The desktop proxy changed. Turn it off in Clashy before applying changes.");
            original = backup.at("original");
        }
        if (current == desired && !previous.empty()) return;
        write_file(file, Values{{"desktop",name},{"original",original},{"applied",desired}}.dump());
        try { adapter.write(current,desired); }
        catch (...) {
            // Retain the recovery record if the desktop committed before reporting an error.
            try {
                use_desktop(name,[&](auto check) {
                    if (check.read(desired)==current) {
                        if (previous.empty()) fs::remove(file);
                        else write_file(file,previous);
                    }
                });
            } catch (...) {}
            throw;
        }
    });
}

void SystemProxy::restore() {
    if (!active()) return;
    auto backup = Values::parse(read_file(file));
    auto const& applied = backup.at("applied");
    auto const& original = backup.at("original");
    use_desktop(backup.at("desktop").get<string>(),[&](auto adapter) {
        auto current = adapter.read(applied);
        auto target = current;
        for (auto const& [key,value] : applied.items()) {
            if (current.at(key) != value) continue;
            auto group = key.substr(0,key.find('/'));
            if (key.contains('/') && (current.at(group + "/host") != applied.at(group + "/host") ||
                (applied.contains(group+"/port") && current.at(group+"/port") != applied.at(group+"/port"))))
                continue;
            target[key] = original.at(key);
        }
        adapter.write(current,target);
        fs::remove(file);
    });
}
}
