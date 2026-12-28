#include "configuration.hpp"
#include "network.hpp"
#include "javascript.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <variant>
#include <yaml.h>

namespace clashy {
namespace {
using std::string;
using std::runtime_error;

struct Scalar {
    string text;
    bool plain{};
    string tag;
};
struct Node {
    using Map = std::map<string, Node>;
    using List = std::vector<Node>;
    std::variant<Scalar, Map, List> value;

    string const& scalar() const {
        if (auto field = std::get_if<Scalar>(&value)) return field->text;
        throw runtime_error("Expected a scalar YAML key or path.");
    }
    Map& map() {
        if (auto fields = std::get_if<Map>(&value)) return *fields;
        throw runtime_error("Expected a YAML mapping.");
    }
    List& list() {
        if (auto entries = std::get_if<List>(&value)) return *entries;
        throw runtime_error("Expected a YAML list.");
    }
};

enum class Document { subscription, mapping, overlay };

struct Reader {
    yaml_parser_t parser{};
    yaml_event_t event{};
    struct Anchor {
        Node value;
        size_t nodes, bytes;
    };
    std::map<string, Anchor> anchors;
    // A cached anchor is a copy, not part of any enclosing anchor's expansion.
    struct Budget {
        size_t nodes = 500'000;
        size_t bytes = 32 << 20;

        void consume(size_t count, size_t size) {
            if (count > nodes || size > bytes) throw runtime_error("Expanded YAML is too large.");
            nodes -= count;
            bytes -= size;
        }
    } document, cache;

    Reader() {
        if (!yaml_parser_initialize(&parser)) throw std::bad_alloc();
    }
    Reader(Reader const&) = delete;
    ~Reader() { yaml_event_delete(&event); yaml_parser_delete(&parser); }

    void advance() {
        yaml_event_delete(&event);
        if (!yaml_parser_parse(&parser, &event))
            throw runtime_error(std::format("YAML line {}. {}", parser.problem_mark.line + 1,
                                            parser.problem ? parser.problem : "Invalid input."));
    }

    static string label(yaml_char_t const* text) {
        return text ? reinterpret_cast<char const*>(text) : "";
    }

    Node read(int depth) {
        if (depth > 100) throw runtime_error("YAML is too deeply nested.");
        auto before = document;
        document.consume(1, 0);
        string anchor;
        Node result;
        switch (event.type) {
        case YAML_ALIAS_EVENT: {
            auto it = anchors.find(label(event.data.alias.anchor));
            if (it == anchors.end()) throw runtime_error("Unknown or recursive YAML alias.");
            document.consume(it->second.nodes, it->second.bytes);
            result = it->second.value;
            break;
        }
        case YAML_SCALAR_EVENT: {
            auto const& s = event.data.scalar;
            anchor = label(s.anchor);
            document.consume(0, s.length);
            auto tag = label(s.tag);
            bool plain = tag.empty() && s.style == YAML_PLAIN_SCALAR_STYLE;
            if (tag == "!" || tag == YAML_STR_TAG) tag.clear();
            document.consume(0, tag.size());
            result.value = Scalar{string(reinterpret_cast<char*>(s.value), s.length), plain, std::move(tag)};
            break;
        }
        case YAML_SEQUENCE_START_EVENT: {
            anchor = label(event.data.sequence_start.anchor);
            advance();
            Node::List list;
            while (event.type != YAML_SEQUENCE_END_EVENT) list.push_back(read(depth + 1));
            result.value = std::move(list);
            break;
        }
        case YAML_MAPPING_START_EVENT: {
            anchor = label(event.data.mapping_start.anchor);
            advance();
            Node::Map fields, inherited;
            while (event.type != YAML_MAPPING_END_EVENT) {
                auto line = event.start_mark.line + 1;
                auto key = read(depth + 1);
                auto const& name = key.scalar();
                auto const& scalar = std::get<Scalar>(key.value);
                auto field = read(depth + 1);
                if ((name == "<<" && scalar.plain) || scalar.tag == "tag:yaml.org,2002:merge") {
                    if (auto list = std::get_if<Node::List>(&field.value)) {
                        for (auto& source : *list) inherited.merge(source.map());
                    } else inherited.merge(field.map());
                } else if (!fields.emplace(name, std::move(field)).second) {
                    throw runtime_error(std::format("Duplicate YAML key at line {}.", line));
                }
            }
            fields.merge(inherited);
            result.value = std::move(fields);
            break;
        }
        default: throw runtime_error("Expected a YAML value.");
        }
        if (!anchor.empty()) {
            auto count = before.nodes - document.nodes, size = before.bytes - document.bytes;
            cache.consume(count, size);
            anchors.insert_or_assign(anchor, Anchor{result, count, size});
        }
        advance();
        return result;
    }

    void start(std::string_view text) {
        if (text.size() > document.bytes) throw runtime_error("YAML exceeds 32 MiB.");
        if (text.empty()) text = ""; // libyaml requires non-null input even for zero bytes.
        yaml_parser_set_input_string(&parser, reinterpret_cast<unsigned char const*>(text.data()), text.size());
        advance(); // stream start
        advance();
    }

    void skip_value() {
        int depth = 0;
        do {
            if (event.type == YAML_MAPPING_START_EVENT || event.type == YAML_SEQUENCE_START_EVENT) ++depth;
            if (event.type == YAML_MAPPING_END_EVENT || event.type == YAML_SEQUENCE_END_EVENT) --depth;
            advance();
        } while (depth > 0);
    }

    Node parse(std::string_view text, Document kind = Document::mapping) {
        start(text);
        if (kind == Document::overlay && event.type == YAML_STREAM_END_EVENT) return Node{Node::Map{}};
        if (event.type != YAML_DOCUMENT_START_EVENT) throw runtime_error("Expected one YAML document.");
        advance();
        auto root = read(0);
        if (root.map().empty() && kind == Document::subscription)
            throw runtime_error("A subscription must contain a non-empty YAML mapping.");
        if (event.type != YAML_DOCUMENT_END_EVENT) throw runtime_error("Expected one YAML document.");
        advance();
        if (event.type != YAML_STREAM_END_EVENT) throw runtime_error("Expected one YAML document.");
        return root;
    }
};

void merge(Node::Map& fields, Node::Map& patch) {
    for (auto& [key, item] : patch) {
        auto& current = fields[key];
        if (std::holds_alternative<Node::Map>(current.value) && std::holds_alternative<Node::Map>(item.value))
            merge(current.map(), item.map());
        else current = std::move(item);
    }
}

void edit(Node::Map& fields, std::string_view path, Node::List* additions, bool prepend = false) {
    if (!path.starts_with('/')) throw runtime_error(std::format("Overlay path “{}” must start with /.", path));
    auto parent = &fields;
    size_t pos = 1;
    for (int depth = 0; depth < 100; ++depth) {
        string key;
        while (pos < path.size() && path[pos] != '/') {
            char c = path[pos++];
            if (c == '~') {
                if (pos == path.size() || (path[pos] != '0' && path[pos] != '1'))
                    throw runtime_error(std::format("Overlay path “{}” has an invalid ~ escape. Use ~0 for ~ and ~1 for /.", path));
                c = path[pos++] == '1' ? '/' : '~';
            }
            key += c;
        }
        if (pos == path.size()) {
            if (!parent) return;
            if (!additions) parent->erase(key);
            else {
                auto& list = parent->try_emplace(key, Node{Node::List{}}).first->second.list();
                list.insert(prepend ? list.begin() : list.end(), std::make_move_iterator(additions->begin()),
                            std::make_move_iterator(additions->end()));
            }
            return;
        }
        // Validate remaining escapes and depth even when removing a missing path.
        if (parent) {
            if (!additions && !parent->contains(key)) parent = nullptr;
            else parent = &parent->try_emplace(key, Node{Node::Map{}}).first->second.map();
        }
        ++pos;
    }
    throw runtime_error("Overlay path is too deep.");
}

void apply_overlay(Node::Map& fields, Node::Map& operations) {
    for (auto const& [key, _] : operations)
        if (key != "merge" && key != "prepend" && key != "append" && key != "remove")
            throw runtime_error(std::format("Unknown YAML overlay operation “{}”. Use merge, prepend, append, or remove.", key));
    if (operations.contains("merge")) merge(fields, operations.at("merge").map());
    for (string op : {"prepend", "append"}) {
        if (!operations.contains(op)) continue;
        for (auto& [path, items] : operations.at(op).map()) edit(fields, path, &items.list(), op == "prepend");
    }
    if (operations.contains("remove"))
        for (auto const& key : operations.at("remove").list()) edit(fields, key.scalar(), nullptr);
}

// Flow-style YAML keeps the distinction between quoted strings and plain
// booleans/numbers. Never splice arbitrary plain text into the output.
void quote(string& output, std::string_view s) {
    output += '"';
    for (unsigned char c : s) {
        if (c < 32 || c == 127) output += std::format("\\u{:04x}", c);
        else {
            if (c == '"' || c == '\\') output += '\\';
            output += static_cast<char>(c);
        }
    }
    output += '"';
}

// A JavaScript overwrite sees YAML scalars as JSON values. Quoted text and
// integers outside JavaScript's safe range must survive as strings.
void json_scalar(string& out, Scalar const& scalar) {
    auto const& text = scalar.text;
    auto const& tag = scalar.tag;
    if (tag == YAML_NULL_TAG) { out += "null"; return; }
    if (!scalar.plain && tag != YAML_BOOL_TAG && tag != YAML_INT_TAG && tag != YAML_FLOAT_TAG)
        return quote(out, text);
    if (text.empty() || text == "~") { out += "null"; return; }
    if (text.size() <= 5) {
        auto lower = text;
        for (char& c : lower) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (lower == "true" || lower == "false" || lower == "null") { out += lower; return; }
    }
    if (text.find_first_of("0123456789.+-") != 0) return quote(out, text);
    auto number = text;
    std::erase(number, '_');
    std::string_view digits(number);
    bool negative = digits.front() == '-';
    if (negative || digits.front() == '+') digits.remove_prefix(1);
    int base = digits.starts_with("0x") ? 16 : digits.starts_with("0o") ? 8 :
               digits.starts_with("0b") ? 2 : 10;
    if (base != 10) digits.remove_prefix(2);
    else if (digits.size() > 1 && digits.front() == '0' && digits.find_first_not_of("01234567") == digits.npos)
        base = 8;
    auto end = digits.data() + digits.size();
    uint64_t magnitude{};
    auto integer = std::from_chars(digits.data(), end, magnitude, base);
    if (integer.ptr == end && integer.ec == std::errc{}) {
        if (magnitude > 9'007'199'254'740'991) return quote(out, text);
        if (negative) out += '-';
        out += std::to_string(magnitude);
        return;
    }
    if (base == 10 && digits.find_first_of(".eE") != digits.npos) {
        double value{};
        auto real = std::from_chars(digits.data(), end, value);
        if (real.ptr == end && real.ec == std::errc{} && std::isfinite(value)) {
            out += std::format("{}", negative ? -value : value);
            return;
        }
    }
    quote(out, text);
}

enum class Format { json, yaml, normalized_yaml };

void emit(string& out, Node const& n, Format format, int depth = 0) {
    if (depth > 100 || out.size() > (32 << 20)) throw runtime_error("Configuration is too large or deeply nested.");
    if (auto scalar = std::get_if<Scalar>(&n.value)) {
        if (format == Format::json) return json_scalar(out, *scalar);
        auto const& s = scalar->text;
        if (!scalar->tag.empty()) {
            if (scalar->tag.find_first_of(" \t\n\r>") != string::npos)
                throw runtime_error("Unsupported YAML tag.");
            out += "!<" + scalar->tag + "> ";
        }
        if (scalar->plain) {
            if (s.empty() || s == "~") { out += "null"; return; }
            // Preserve spelling in editable YAML. Windows and Linux normalize
            // short literals such as mixed-case booleans and hex ports.
            constexpr auto plain = "0123456789.+-_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"sv;
            auto safe = format == Format::normalized_yaml ? "0123456789.+-eE"sv : plain;
            if (s != "-" && s.find_first_not_of(safe) == string::npos) {
                out += s;
                return;
            }
            if (format == Format::normalized_yaml && s.size() <= 5) return json_scalar(out, *scalar);
        }
        quote(out, s);
    } else if (auto list = std::get_if<Node::List>(&n.value)) {
        out += '[';
        for (auto const& item : *list) {
            if (out.back() != '[') out += ',';
            emit(out, item, format, depth + 1);
        }
        out += ']';
    } else {
        out += '{';
        for (auto const& [key, value] : std::get<Node::Map>(n.value)) {
            if (out.back() != '{') out += ',';
            quote(out, key);
            out += ": ";
            emit(out, value, format, depth + 1);
        }
        out += '}';
    }
}

string serialize(Node const& root, Format format) {
    string result;
    emit(result, root, format);
    if (result.size() > (32 << 20)) throw runtime_error("Configuration exceeds 32 MiB.");
    return result;
}
}

ListenerRelease listeners_to_release(std::string_view yaml, int mixed, int socks) {
    if (!mixed && !socks) return {};
    // Compilation has already expanded aliases. Only read the top-level
    // listener scalars, without rebuilding large proxy and rule lists.
    Reader reader;
    reader.start(yaml);
    reader.advance(); // document start
    if (reader.event.type != YAML_MAPPING_START_EVENT) throw runtime_error("Expected a YAML mapping.");
    reader.advance();
    int http{}, next_socks{};
    while (reader.event.type != YAML_MAPPING_END_EVENT) {
        auto key = reader.read(1);
        auto const& name = key.scalar();
        if ((name != "port" && name != "socks-port") || reader.event.type != YAML_SCALAR_EVENT) {
            reader.skip_value();
            continue;
        }
        auto field = reader.read(1);
        string text;
        json_scalar(text, std::get<Scalar>(field.value));
        int value{};
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data(), end, value);
        if (result.ec == std::errc{} && result.ptr == end)
            (name == "port" ? http : next_socks) = value;
    }
    // Mihomo binds HTTP, then SOCKS, then mixed. A later listener still
    // owns its old port when an earlier one tries to bind it.
    return {.mixed = mixed && (mixed == http || mixed == next_socks),
            .socks = socks && socks == http};
}

void validate_yaml(std::string_view yaml) {
    Reader{}.parse(yaml, Document::subscription);
}

std::string setting_mode(std::string_view yaml, RoutingMode mode) {
    auto root = Reader{}.parse(yaml);
    root.map()["mode"] = Node{Scalar{string(mode_keys.at(static_cast<size_t>(mode))), false, {}}};
    return serialize(root, Format::yaml);
}

std::string setting_tun(std::string_view yaml, bool enabled, int fd, bool helper_dns) {
    auto root = Reader{}.parse(yaml);
    auto& tun = root.map().at("tun").map();
    tun["enable"] = Node{Scalar{enabled ? "true" : "false", true, {}}};
    tun.erase("file-descriptor");
    if (fd > 0)
        tun["file-descriptor"] = Node{Scalar{std::to_string(fd), true, {}}};
    // On Linux only the helper should touch systemd-resolved. The core can
    // otherwise prompt for authorization during teardown, even with an FD.
    // Keep packet interception (dns-hijack) independent of OS registration.
    if (helper_dns) tun["dns-mode"] = Node{Scalar{"disabled", false, {}}};
    return serialize(root, Format::yaml);
}

bool same_tun(std::string_view before, std::string_view after) {
    // The core derives its interface addresses from these fields. Skip large
    // rule and proxy lists in the already compiled, alias-free documents.
    auto inputs = [](std::string_view yaml) {
        Reader reader;
        reader.start(yaml);
        reader.advance();
        if (reader.event.type != YAML_MAPPING_START_EVENT) throw runtime_error("Expected a YAML mapping.");
        reader.advance();
        Node::Map result;
        while (reader.event.type != YAML_MAPPING_END_EVENT) {
            auto key = reader.read(1);
            auto const& name = key.scalar();
            if (name == "tun" || name == "ipv6") result.emplace(name, reader.read(1));
            else if (name == "dns" && reader.event.type == YAML_MAPPING_START_EVENT) {
                auto dns = reader.read(1);
                auto range = dns.map().find("fake-ip-range");
                if (range != dns.map().end()) result.emplace("range", std::move(range->second));
            } else reader.skip_value();
        }
        return serialize(Node{std::move(result)}, Format::yaml);
    };
    return before == after || inputs(before) == inputs(after);
}

namespace {
string compile(std::string_view yaml, Document kind, ConfigOptions const& options,
               auto const& overwrites, uint16_t port, std::string_view secret) {
    auto root = Reader{}.parse(yaml, kind);
    for (auto const& item : overwrites) {
        if (item.source.find_first_not_of(" \t\r\n") == string::npos) continue;
        try {
            if (item.mode == OverwriteMode::yaml) {
                auto patch = Reader{}.parse(item.source, Document::overlay);
                apply_overlay(root.map(), patch.map());
            } else {
                string input;
                emit(input, root, Format::json);
                root = Reader{}.parse(run_javascript(item.source, input));
            }
        } catch (std::exception const& e) {
            throw runtime_error(std::format("Stopped at overwrite “{}”. {}", item.name, e.what()));
        }
    }
    auto& fields = root.map();
    auto plain = [](string s) { return Node{Scalar{std::move(s), true, {}}}; };
    auto text = [](std::string_view s) { return Node{Scalar{string(s), false, {}}}; };
    std::set<uint16_t> ports;
    auto listener = [&](string key, std::optional<uint16_t> number) {
        if (!number) return;
        if (*number && !ports.insert(*number).second)
            throw runtime_error("Use a different port for each proxy listener.");
        if (*number == 0 && key != "mixed-port") fields.erase(key);
        else fields[std::move(key)] = plain(std::to_string(*number));
    };
    listener("mixed-port", options.mixed);
    listener("port", options.http);
    listener("socks-port", options.socks);
    if (!options.http && !options.socks && !fields.contains("mixed-port") &&
        !fields.contains("port") && !fields.contains("socks-port"))
        fields["mixed-port"] = plain("7890");
    if (options.mode) fields["mode"] = text(mode_keys.at(static_cast<size_t>(*options.mode)));
    if (options.log_level) fields["log-level"] = text(log_level_keys.at(static_cast<size_t>(*options.log_level)));
    auto flag = [&](Node::Map& map, string key, std::optional<bool> value) {
        if (value) map[std::move(key)] = plain(*value ? "true" : "false");
    };
    auto cidrs = [&](std::vector<string> const& values) {
        Node::List ranges;
        ranges.reserve(values.size());
        for (auto const& cidr : values) {
            static_cast<void>(Prefix{cidr});
            ranges.push_back(text(cidr));
        }
        return Node{std::move(ranges)};
    };
    flag(fields, "allow-lan", options.lan);
    flag(fields, "tcp-concurrent", options.tcp);
    flag(fields, "ipv6", options.ipv6);
    if (options.allowed) fields["lan-allowed-ips"] = cidrs(*options.allowed);

    // Apply these last so neither subscriptions nor overlays can expose the controller.
    fields["external-controller"] = text(std::format("127.0.0.1:{}", port));
    fields["secret"] = text(secret);
    fields["external-controller-cors"] = Node{Node::Map{
        {"allow-origins", Node{Node::List{}}}, {"allow-private-network", plain("false")}}};
    for (auto key : {"external-controller-tls", "external-controller-unix", "external-controller-pipe",
                     "external-ui", "external-ui-url", "external-doh-server"}) fields.erase(key);
    auto mapping = [&](string key) -> Node::Map& {
        auto& node = fields[std::move(key)];
        if (!std::holds_alternative<Node::Map>(node.value)) node.value = Node::Map{};
        return node.map();
    };
    mapping("profile")["store-selected"] = plain("false");

    // Accept network options from the profile, never an active session.
    auto& tun = mapping("tun");
    tun["enable"] = plain("false");
    tun.erase("file-descriptor");
    if (!options.tun_stack.empty()) {
        if (std::ranges::find(tun_stack_keys, options.tun_stack) == tun_stack_keys.end())
            throw runtime_error("Choose a supported TUN stack.");
        tun["stack"] = text(options.tun_stack);
    }
    if (options.tun_mtu) {
        if (!*options.tun_mtu) throw runtime_error("Enter a positive TUN MTU or leave it blank.");
        tun["mtu"] = plain(std::to_string(*options.tun_mtu));
    }
    flag(tun, "auto-route", options.tun_auto_route);
    flag(tun, "auto-detect-interface", options.tun_auto_detect_interface);
    flag(tun, "strict-route", options.tun_strict_route);
    if (!options.tun_exclusions.empty()) {
        // Mihomo appends the per-family lists to the unified exclusions.
        tun["route-exclude-address"] = cidrs(options.tun_exclusions);
        tun.erase("inet4-route-exclude-address");
        tun.erase("inet6-route-exclude-address");
    }
    auto dns = fields.find("dns");
    if (dns == fields.end() || !std::holds_alternative<Node::Map>(dns->second.value) || dns->second.map().empty()) {
        tun.try_emplace("dns-mode", text("disabled"));
        tun.try_emplace("dns-hijack", Node{Node::List{}});
    }
    if (fields.contains("listeners") && std::holds_alternative<Node::List>(fields.at("listeners").value)) {
        std::erase_if(fields.at("listeners").list(), [kind](Node& item) {
            // The macOS editor preserves unrecognized entries. Desktop
            // subscription compilation validates each listener and its type.
            if (kind == Document::mapping && !std::holds_alternative<Node::Map>(item.value)) return false;
            auto& data = item.map();
            auto type = data.find("type");
            if (type == data.end()) return false;
            if (kind == Document::mapping && !std::holds_alternative<Scalar>(type->second.value)) return false;
            return type->second.scalar() == "tun";
        });
    }
    return serialize(root, kind == Document::subscription ? Format::normalized_yaml : Format::yaml);
}
}

std::string configuration(std::string_view yaml, ConfigOptions const& options,
                          std::span<OverwriteStep const> overwrites, uint16_t port, std::string_view secret) {
    return compile(yaml, Document::mapping, options, overwrites, port, secret);
}

std::string subscription_configuration(std::string_view yaml, ConfigOptions const& options,
                                       std::span<OverwriteStep const* const> overwrites,
                                       uint16_t port, std::string_view secret) {
    auto steps = overwrites | std::views::transform([](auto item) -> auto const& { return *item; });
    return compile(yaml, Document::subscription, options, steps, port, secret);
}

ConfigChange ConfigOptions::change_from(ConfigOptions const& previous) const {
    if (*this == previous) return ConfigChange::unchanged;
    // Removing a mode override needs the original profile, not just a PATCH.
    if (mode && mode != previous.mode) {
        auto patched = previous;
        patched.mode = mode;
        if (*this == patched) return ConfigChange::mode;
    }
    return ConfigChange::reload;
}
}
