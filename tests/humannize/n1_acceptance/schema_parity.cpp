#include "eda-core/SchemaRegistry.h"
#include <eda/api/ProContextScope.h>
#include <fstream>
#include <iostream>
#include <string>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string root = argv[1];
    auto read = [](const std::string& path) { std::ifstream f(path); if (!f) throw std::runtime_error("missing " + path); return eda::Json::parse(f); };
    try {
        eda::SimpleSchemaRegistry registry;
        registry.SetStrictRefs(true);
        for (const auto& name : {"context", "problem", "evidence", "claim"})
            if (!registry.RegisterSchema(name, read(root + "/" + name + ".schema.json"))) return 2;
        const auto cases = read(root + "/golden.json");
        if (!cases.is_array() || cases.size() < 45) return 2;
        std::size_t refusals = 0;
        for (const auto& c : cases) {
            if (!c.at("valid").get<bool>()) ++refusals;
            std::string error;
            bool actual = registry.Validate(c.at("schema").get<std::string>(), c.at("document"), error);
            if (actual != c.at("valid").get<bool>()) { std::cerr << c.at("name") << ": " << error << "\n"; return 1; }
        }
        if (refusals < 12) {
            std::cerr << "N1-T02 requires at least twelve schema refusal cases\n";
            return 2;
        }
        const auto subsetCases = read(root + "/subset_golden.json");
        for (const auto& c : subsetCases) {
            const std::string id = "subset-" + c.at("name").get<std::string>();
            if (!registry.RegisterSchema(id, c.at("schema"))) return 2;
            std::string error;
            const bool actual = registry.Validate(id, c.at("document"), error);
            if (actual != c.at("valid").get<bool>()) {
                std::cerr << id << ": " << error << "\n";
                return 1;
            }
        }
        std::cout << subsetCases.size() << " subset edge cases passed\n";
        const auto scopes = read(root + "/scope_golden.json");
        if (!scopes.is_array() || scopes.size() < 8) return 2;
        for (const auto& c : scopes) {
            if (eda::SameProScope(c.at("left"), c.at("right")) != c.at("matches").get<bool>()) {
                std::cerr << "scope mismatch: " << c.at("name") << "\n";
                return 1;
            }
        }
        if (!registry.RegisterSchema("ref_cycle", eda::Json::parse(R"json({
            "$schema":"http://json-schema.org/draft-07/schema#",
            "definitions":{"loop":{"$ref":"#/definitions/loop"}},
            "$ref":"#/definitions/loop"
        })json"))) return 2;
        std::string refError;
        if (registry.Validate("ref_cycle", nullptr, refError) ||
            refError.find("chain too deep") == std::string::npos) {
            std::cerr << "cyclic reference must remain bounded\n";
            return 1;
        }
        if (!registry.RegisterSchema("property_bounds", {{"type", "object"}, {"minProperties", 1}, {"maxProperties", 2}})) return 2;
        std::string error;
        if (registry.Validate("property_bounds", eda::Json::object(), error) ||
            !registry.Validate("property_bounds", {{"a", 1}}, error) ||
            !registry.Validate("property_bounds", {{"a", 1}, {"b", 2}}, error) ||
            registry.Validate("property_bounds", {{"a", 1}, {"b", 2}, {"c", 3}}, error)) {
            std::cerr << "object property bounds failed\n";
            return 1;
        }
        std::cout << cases.size() << " shared cases passed (" << refusals << " refusals)\n";
    } catch (const std::exception& e) { std::cerr << e.what() << "\n"; return 2; }
}



