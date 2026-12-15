#ifndef NEURALYZER_JSON_HELPERS_HPP
#define NEURALYZER_JSON_HELPERS_HPP

#include "nlohmann/json.hpp"

#include <cctype>
#include <cstddef>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Check whether @p s conforms strictly to the RFC 8259 JSON number grammar.
 *
 * Rejects leading zeros such as "0424", "007", or "-01" so digit-only identifiers remain strings.
 */
[[nodiscard]] inline bool isStrictRfc8259Number(std::string_view const s) {
    if (s.empty()) {
        return false;
    }
    std::size_t i = 0;
    if (s[i] == '-') {
        ++i;
    }
    if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
        return false;
    }
    if (s[i] == '0') {
        ++i;
        if (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            return false;
        }
    } else {
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
            return false;
        }
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            ++i;
        }
        if (i >= s.size() || std::isdigit(static_cast<unsigned char>(s[i])) == 0) {
            return false;
        }
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
            ++i;
        }
    }
    return i == s.size();
}

inline bool requiredFieldsExist(
        nlohmann::basic_json<> const & item,
        std::vector<std::string> const & requiredFields,
        std::string const & base_error_message) {

    std::vector<std::string> missingFields;

    for (auto const & field: requiredFields) {
        if (!item.contains(field)) {
            missingFields.push_back(field);
        }
    }

    if (!missingFields.empty()) {
        std::cout << base_error_message << std::endl;
        std::cout << "Missing required fields: ";
        for (auto const & field: missingFields) {
            std::cout << field << " ";
        }
        std::cout << std::endl;
        return false;
    }
    return true;
}

#endif//NEURALYZER_JSON_HELPERS_HPP
