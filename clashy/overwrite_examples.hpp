#pragma once

namespace clashy {
struct OverwriteExample {
    const wchar_t* name;
    const wchar_t* source;
};

inline constexpr OverwriteExample yaml_examples[]{
    {L"All Overlay Operations", LR"(# Update nested keys or replace whole lists.
merge:
  log-level: info
  dns:
    ipv6: false

# Insert rules ahead of the subscription's rules.
prepend:
  /rules:
    - DOMAIN,api.example.org,DIRECT
    - DOMAIN-SUFFIX,example.net,DIRECT

# Add to an existing list or create it.
append:
  /dns/nameserver:
    - 1.1.1.1

# Use ~1 for / and ~0 for ~ inside a key.
remove:
  - /hosts/legacy.example.org
  # - /rule-providers/corp~1legacy~0old)"},
    {L"Route a Domain Directly", LR"(prepend:
  /rules:
    - DOMAIN-SUFFIX,example.org,DIRECT)"},
    {L"Replace DNS Nameservers", LR"(merge:
  dns:
    nameserver:
      - 1.1.1.1
      - 9.9.9.9)"}
};

inline constexpr OverwriteExample javascript_examples[]{
    {L"Starter Function", LR"(function overwrite(upstream) {
  return { ...upstream };
})"},
    {L"Set Proxy Group Test URL", LR"(function overwrite(upstream) {
  const groups = upstream["proxy-groups"];
  if (!Array.isArray(groups)) return { ...upstream };
  return {
    ...upstream,
    "proxy-groups": groups.map(group => ({
      ...group,
      url: "http://cp.cloudflare.com/generate_204",
    })),
  };
})"},
    {L"Remove Duplicate Rules", LR"(function overwrite(upstream) {
  if (!Array.isArray(upstream.rules)) return { ...upstream };
  return { ...upstream, rules: [...new Set(upstream.rules)] };
})"}
};
}
