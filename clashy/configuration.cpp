#include "configuration.hpp"
#include "network.hpp"
#include "javascript.hpp"

#include <cmath>
#include <stdexcept>

#include <charconv>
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

struct Reader {
    yaml_parser_t parser{};
    yaml_event_t event{};
    struct Anchor {
        Node value;
        size_t nodes, bytes;
    };
    std::map<string, Anchor> anchors;
    size_t nodes = 500'000;
    size_t budget = 32 << 20;

    Reader() {
        if (!yaml_parser_initialize(&parser)) throw std::bad_alloc();
    }
    Reader(Reader const&) = delete;
    ~Reader() { yaml_event_delete(&event); yaml_parser_delete(&parser); }

    void advance() {
        yaml_event_delete(&event);
        if (!yaml_parser_parse(&parser, &event))
            throw runtime_error(std::format("Invalid YAML at line {}.", parser.problem_mark.line + 1));
    }

    void consume(size_t count, size_t bytes) {
        if (count > nodes || bytes > budget) throw runtime_error("Expanded YAML is too large.");
        nodes -= count;
        budget -= bytes;
    }

    static string label(yaml_char_t const* text) {
        return text ? reinterpret_cast<char const*>(text) : "";
    }

    Node read(int depth) {
        if (depth > 100) throw runtime_error("YAML is too deeply nested.");
        auto before = nodes, bytes = budget;
        consume(1, 0);
        string anchor;
        Node result;
        switch (event.type) {
        case YAML_ALIAS_EVENT: {
            auto it = anchors.find(label(event.data.alias.anchor));
            if (it == anchors.end()) throw runtime_error("Unknown or recursive YAML alias.");
            consume(it->second.nodes, it->second.bytes);
            result = it->second.value;
            break;
        }
        case YAML_SCALAR_EVENT: {
            auto const& s = event.data.scalar;
            anchor = label(s.anchor);
            consume(0, s.length);
            auto tag = label(s.tag);
            bool plain = tag.empty() && s.style == YAML_PLAIN_SCALAR_STYLE;
            if (tag == "!" || tag == YAML_STR_TAG) tag.clear();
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
                auto key = read(depth + 1);
                auto const& name = key.scalar();
                auto const& scalar = std::get<Scalar>(key.value);
                auto field = read(depth + 1);
                if ((name == "<<" && scalar.plain) || scalar.tag == "tag:yaml.org,2002:merge") {
                    if (auto list = std::get_if<Node::List>(&field.value)) {
                        for (auto& source : *list) inherited.merge(source.map());
                    } else inherited.merge(field.map());
                } else if (!fields.emplace(name, std::move(field)).second) {
                    throw runtime_error("Duplicate key in YAML mapping.");
                }
            }
            fields.merge(inherited);
            result.value = std::move(fields);
            break;
        }
        default: throw runtime_error("Expected a YAML value.");
        }
        if (!anchor.empty()) {
            auto count = before - nodes, size = bytes - budget;
            consume(count, size);
            anchors.insert_or_assign(anchor, Anchor{result, count, size});
        }
        advance();
        return result;
    }

    Node parse(string const& text, bool allow_empty = false) {
        if (text.size() > budget) throw runtime_error("YAML exceeds 32 MiB.");
        yaml_parser_set_input_string(&parser, reinterpret_cast<unsigned char const*>(text.data()), text.size());
        advance(); // stream start
        advance();
        if (allow_empty && event.type == YAML_STREAM_END_EVENT) return Node{Node::Map{}};
        if (event.type != YAML_DOCUMENT_START_EVENT) throw runtime_error("Expected a YAML document.");
        advance();
        auto root = read(0);
        if (root.map().empty() && !allow_empty) throw runtime_error("The YAML configuration is empty.");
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

void edit(Node::Map& fields, string const& path, Node::List* additions, bool prepend = false) {
    if (!path.starts_with('/')) throw runtime_error("An overlay path must start with /.");
    auto parent = &fields;
    size_t pos = 1;
    for (int depth = 0; depth < 100; ++depth) {
        string key;
        while (pos < path.size() && path[pos] != '/') {
            char c = path[pos++];
            if (c == '~') {
                if (pos == path.size() || (path[pos] != '0' && path[pos] != '1'))
                    throw runtime_error("Invalid overlay path escape. Use ~0 or ~1.");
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
            throw runtime_error("Unknown YAML overlay operation.");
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
void quote(string& output, string const& s) {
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

void emit(string& out, Node const& n, bool json, int depth = 0) {
    if (depth > 100 || out.size() > (32 << 20)) throw runtime_error("Configuration is too large or deeply nested.");
    if (auto scalar = std::get_if<Scalar>(&n.value)) {
        if (json) return json_scalar(out, *scalar);
        auto const& s = scalar->text;
        if (!scalar->tag.empty()) {
            if (scalar->tag.find_first_of(" \t\n\r>") != string::npos)
                throw runtime_error("Unsupported YAML tag.");
            out += "!<" + scalar->tag + "> ";
        }
        if (scalar->plain) {
            if (s.empty() || s == "~") { out += "null"; return; }
            if (s.find_first_not_of("0123456789.+-eE") == string::npos) { out += s; return; }
            if (s.size() <= 5) return json_scalar(out, *scalar);
        }
        quote(out, s);
    } else if (auto list = std::get_if<Node::List>(&n.value)) {
        out += '[';
        for (auto const& item : *list) {
            if (out.back() != '[') out += ',';
            emit(out, item, json, depth + 1);
        }
        out += ']';
    } else {
        out += '{';
        for (auto const& [key, value] : std::get<Node::Map>(n.value)) {
            if (out.back() != '{') out += ',';
            quote(out, key);
            out += ": ";
            emit(out, value, json, depth + 1);
        }
        out += '}';
    }
}
}

ListenerPorts listener_ports(std::string const& yaml) {
    auto root = Reader{}.parse(yaml);
    auto& fields = root.map();
    auto port = [&](char const* key) {
        auto it = fields.find(key);
        if (it == fields.end()) return 0;
        auto& text = it->second.scalar();
        int value{};
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data(), end, value);
        return result.ec == std::errc{} && result.ptr == end ? value : 0;
    };
    return {port("port"), port("socks-port"), port("mixed-port")};
}

void validate_yaml(std::string const& yaml) {
    Reader{}.parse(yaml);
}

std::string configuration(std::string const& yaml, Settings const& settings,
                          uint16_t port, std::string_view secret) {
    auto root = Reader{}.parse(yaml);
    for (auto item : settings.active_overwrites()) {
        if (item->source.find_first_not_of(" \t\r\n") == string::npos) continue;
        try {
            if (item->mode == OverwriteMode::yaml) {
                auto patch = Reader{}.parse(item->source, true);
                apply_overlay(root.map(), patch.map());
            } else {
                string input;
                emit(input, root, true);
                root = Reader{}.parse(run_javascript(item->source, input), true);
            }
        } catch (std::exception const& e) {
            throw runtime_error(std::format("Stopped at overwrite “{}”. {}", item->name, e.what()));
        }
    }
    auto& fields = root.map();
    auto const& options = settings.options;
    auto plain = [](string s) { return Node{Scalar{std::move(s), true, {}}}; };
    auto text = [](string s) { return Node{Scalar{std::move(s), false, {}}}; };
    std::set<unsigned> ports;
    auto listener = [&](string const& key, string const& s) {
        if (s.empty()) return;
        unsigned n{};
        auto result = std::from_chars(s.data(), s.data() + s.size(), n);
        if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || n > 65535)
            throw runtime_error("Enter a port between 0 and 65535 or leave it blank.");
        if (n && !ports.insert(n).second)
            throw runtime_error("Use a different port for each proxy listener.");
        if (n == 0 && key != "mixed-port") fields.erase(key);
        else fields[key] = plain(std::to_string(n));
    };
    listener("mixed-port", options.mixed);
    listener("port", options.http);
    listener("socks-port", options.socks);
    if (options.http.empty() && options.socks.empty() && !fields.contains("mixed-port") &&
        !fields.contains("port") && !fields.contains("socks-port"))
        fields["mixed-port"] = plain("7890");
    if (options.mode >= 0) fields["mode"] = text(string(mode_keys.at(options.mode)));
    if (!options.log_level.empty()) fields["log-level"] = text(options.log_level);
    if (options.lan) fields["allow-lan"] = plain(options.lan == 1 ? "true" : "false");
    if (!options.allowed.empty()) {
        Node::List ranges;
        for (auto const& cidr : options.allowed) {
            static_cast<void>(Prefix{cidr});
            ranges.push_back(text(cidr));
        }
        fields["lan-allowed-ips"] = Node{std::move(ranges)};
    }
    if (options.tcp) fields["tcp-concurrent"] = plain(options.tcp == 1 ? "true" : "false");
    if (options.ipv6) fields["ipv6"] = plain(options.ipv6 == 1 ? "true" : "false");

    // Apply these last so neither subscriptions nor overlays can expose the controller.
    fields["external-controller"] = text(std::format("127.0.0.1:{}", port));
    fields["secret"] = text(string(secret));
    fields["external-controller-cors"] = Node{Node::Map{
        {"allow-origins", Node{Node::List{}}}, {"allow-private-network", plain("false")}}};
    for (auto key : {"external-controller-tls", "external-controller-unix", "external-controller-pipe",
                     "external-ui", "external-ui-url", "external-doh-server"}) fields.erase(key);
    auto mapping = [&](string const& key) -> Node::Map& {
        auto& node = fields[key];
        if (!std::holds_alternative<Node::Map>(node.value)) node.value = Node::Map{};
        return node.map();
    };
    mapping("profile")["store-selected"] = plain("false");
    mapping("tun")["enable"] = plain("false");
    if (fields.contains("listeners") && std::holds_alternative<Node::List>(fields.at("listeners").value)) {
        std::erase_if(fields.at("listeners").list(), [](Node& item) {
            auto& data = item.map();
            return data.contains("type") && data.at("type").scalar() == "tun";
        });
    }
    string result;
    emit(result, root, false);
    if (result.size() > (32 << 20)) throw runtime_error("Configuration exceeds 32 MiB.");
    return result;
}
}
