/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/graph.hpp"

#include "../include/diagnostic.hpp"
#include "../include/parser.hpp"

namespace {

struct Node {
    enum Kind { TYPE, TRAIT, FUNCTION } kind = TYPE;
    string stereotype;
    bool unrestricted = false; // there is no `uses only`
};

struct Graph {
    map<string, Node> nodes;
    std::set<pair<string, string>> uses;
    map<pair<string, string>, vector<string>> writes; // the fields
};

Graph build_graph(const vector<SpecDef> &specs) {
    Graph graph;
    map<string, const SpecDef *> stereotypes;
    map<string, std::set<string>> members; // stereotype -> types
    for (auto &entry : g_struct_defs) graph.nodes[entry.first];
    for (auto &entry : g_class_defs) graph.nodes[entry.first].kind = entry.second.is_trait ? Node::TRAIT : Node::TYPE;
    for (auto &spec : specs) {
        if (spec.kind == SpecDef::STEREOTYPE) stereotypes[spec.name] = &spec;
        else if (spec.kind == SpecDef::TRAIT) graph.nodes[spec.name].kind = Node::TRAIT;
        else if (spec.kind == SpecDef::FUNCTION) graph.nodes[spec.name].kind = Node::FUNCTION;
        else if (spec.kind == SpecDef::TYPE) {
            graph.nodes[spec.name].stereotype = spec.stereotype.name;
            if (!spec.stereotype.name.empty()) members[spec.stereotype.name].insert(spec.name);
        }
    }
    // The types and functions of the program in a list. The rest are C functions.
    auto names_in = [&](const SpecList &list) {
        std::set<string> names;
        for (auto &item : list.names) {
            if (stereotypes.count(item.name)) names.insert(members[item.name].begin(), members[item.name].end());
            else if (graph.nodes.count(item.name)) names.insert(item.name);
        }
        return names;
    };
    // `used only by` of the stereotype of a type limits what can use it.
    auto usable = [&](const string &name, const string &user) {
        auto it = stereotypes.find(graph.nodes.at(name).stereotype);
        return it == stereotypes.end() || !it->second->used_by.present || names_in(it->second->used_by).count(user) > 0;
    };
    for (auto &spec : specs) {
        if (spec.kind != SpecDef::TYPE && spec.kind != SpecDef::FUNCTION) continue;
        auto it = stereotypes.find(spec.stereotype.name);
        const SpecDef *stereotype = it == stereotypes.end() ? nullptr : it->second;
        bool limited = stereotype && stereotype->uses.present;
        // The spec and its stereotype must both allow a name.
        auto allowed = names_in(spec.uses.present || !limited ? spec.uses : stereotype->uses);
        auto limit = limited ? names_in(stereotype->uses) : allowed;
        for (auto &name : allowed)
            if (name != spec.name && limit.count(name) && usable(name, spec.name)) graph.uses.insert({spec.name, name});
        graph.nodes[spec.name].unrestricted = !spec.uses.present && !limited;
        for (auto &item : spec.writes.names)
            if (item.owner != "this" && item.owner != spec.name && graph.nodes.count(item.owner) &&
                usable(item.owner, spec.name))
                graph.writes[{spec.name, item.owner}].push_back(item.name);
    }
    return graph;
}

void keep_around(Graph &graph, const std::set<string> &focus) {
    std::set<string> kept = focus;
    auto connected = [&](const pair<string, string> &edge) {
        if (!focus.count(edge.first) && !focus.count(edge.second)) return false;
        kept.insert(edge.first);
        kept.insert(edge.second);
        return true;
    };
    for (auto it = graph.uses.begin(); it != graph.uses.end();) it = connected(*it) ? std::next(it) : graph.uses.erase(it);
    for (auto it = graph.writes.begin(); it != graph.writes.end();)
        it = connected(it->first) ? std::next(it) : graph.writes.erase(it);
    for (auto it = graph.nodes.begin(); it != graph.nodes.end();)
        it = kept.count(it->first) ? std::next(it) : graph.nodes.erase(it);
}

// The prefix keeps names such as `end` apart from the keywords of Mermaid.
string id(const string &name) { return "n_" + name; }

void print_mermaid(const Graph &graph, std::ostream &out) {
    auto print_node = [&](const string &indent, const string &name, const Node &node) {
        const char *open = node.kind == Node::TRAIT ? "{{" : node.kind == Node::FUNCTION ? "([" : "[";
        const char *close = node.kind == Node::TRAIT ? "}}" : node.kind == Node::FUNCTION ? "])" : "]";
        out << indent << id(name) << open << '"' << name << '"' << close << (node.unrestricted ? ":::unrestricted" : "") << "\n";
    };
    out << "flowchart LR\n";
    map<string, vector<string>> groups;
    bool unrestricted = false;
    for (auto &entry : graph.nodes) {
        groups[entry.second.stereotype].push_back(entry.first);
        unrestricted = unrestricted || entry.second.unrestricted;
    }
    for (auto &group : groups) {
        bool grouped = !group.first.empty();
        if (grouped) out << "    subgraph s_" << group.first << "[\"" << group.first << "\"]\n";
        for (auto &name : group.second) print_node(grouped ? "        " : "    ", name, graph.nodes.at(name));
        if (grouped) out << "    end\n";
    }
    for (auto &edge : graph.uses) out << "    " << id(edge.first) << " --> " << id(edge.second) << "\n";
    for (auto &edge : graph.writes) {
        out << "    " << id(edge.first.first) << " -. \"";
        for (size_t i = 0; i < edge.second.size(); ++i) out << (i ? ", " : "") << edge.second[i];
        out << "\" .-> " << id(edge.first.second) << "\n";
    }
    if (unrestricted) out << "    classDef unrestricted stroke-dasharray: 5 5\n";
}

} // namespace

int run_graph(const string &file, const GraphOptions &options, std::ostream &out, std::ostream &err) {
    Graph graph;
    try {
        Parser parser;
        auto &specs = parser.parse_specs(file);
        if (!options.flow.empty()) {
            for (auto &flow : parser.getFlows()) {
                if (flow.name != options.flow) continue;
                print_flow(flow, out);
                return 0;
            }
            err << "error: '" << options.flow << "' is not a flow" << std::endl;
            return 1;
        }
        if (!options.relation.empty()) {
            for (auto &relation : parser.getRelations()) {
                if (relation.name != options.relation) continue;
                print_relation(relation, specs, out);
                return 0;
            }
            err << "error: '" << options.relation << "' is not a relation" << std::endl;
            return 1;
        }
        graph = build_graph(specs);
    } catch (const std::exception &e) {
        err << "error: " << e.what() << std::endl;
        return 1;
    }
    for (auto &name : options.focus) {
        if (graph.nodes.count(name)) continue;
        err << "error: '" << name << "' is not a type or function in the graph" << std::endl;
        return 1;
    }
    if (!options.focus.empty()) keep_around(graph, options.focus);
    print_mermaid(graph, out);
    return 0;
}
