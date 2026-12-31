#pragma once
#include <litehtml/css_tokenizer.h>
#include <litehtml/string_id.h>
#include <memory>

namespace litehtml {
class document;
class element;
struct container_query;

bool is_container_name(const css_token& token);
bool container_has_name(const element& candidate, string_id name);
std::shared_ptr<const container_query> parse_container_query(const css_token_vector& tokens,
    const std::shared_ptr<document>& doc, const std::shared_ptr<const container_query>& outer);
bool matches_container_query(const container_query& query, element& subject, bool pseudo = false);
} // namespace litehtml
