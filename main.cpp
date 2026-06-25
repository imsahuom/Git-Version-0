#include <iostream>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <queue>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <chrono>
#include <iomanip>
#include <random>
#include <cctype>
#include <cmath>

// ============================================================================
// DESIGN PHILOSOPHY & CONCEPT OVERVIEW
// ============================================================================
// Inspired by the first-ever Git commit (April 2005) by Linus Torvalds, this
// project is built on minimalism, self-containment, and memory efficiency.
// 
// 1. COMPRESSED SPARSE ROW (CSR) GRAPH REPRESENTATION:
//    Instead of using a std::vector<std::vector<int>> (which incurs a 24-byte
//    header overhead and individual heap allocation/fragmentation for every node),
//    we store all edges in a single, contiguous std::vector<int> array. 
//    A separate 'offsets' array stores the index where each node's neighbors start.
//    This eliminates overhead and guarantees perfect cache locality.
// 
// 2. O(1) RELATIONSHIP LOOKUP:
//    To verify if user U and user V are already friends, we pack their sorted
//    integer IDs into a single 64-bit unsigned integer (uint64_t) and look
//    it up in a global std::unordered_set.
// 
// 3. BFS RECOMMENDATION & SHORTEST PATHS:
//    - 2-Hop neighborhood traversal identifies friends-of-friends.
//    - Candidates are ranked by mutual friend count.
//    - BFS shortest path search maps the connection trail (e.g. U -> A -> B -> V)
//      to show why a user is recommended.
// ============================================================================

struct Recommendation {
    int user_id;
    int mutual_friends_count;
    std::vector<int> mutual_friends;
};

class SocialGraph {
public:
    int num_nodes = 0;
    std::vector<std::string> id_to_name;
    std::unordered_map<std::string, int> name_to_id;
    
    // CSR (Compressed Sparse Row) representation vectors
    std::vector<int> offsets;
    std::vector<int> edges;
    
    // Fast O(1) edge lookup: packs two 32-bit IDs (u < v) into a 64-bit int
    std::unordered_set<uint64_t> edge_set;

    void add_user(const std::string& name) {
        if (name_to_id.find(name) == name_to_id.end()) {
            name_to_id[name] = num_nodes;
            id_to_name.push_back(name);
            num_nodes++;
        }
    }

    int get_id(const std::string& name) const {
        auto it = name_to_id.find(name);
        if (it == name_to_id.end()) return -1;
        return it->second;
    }

    const std::string& get_name(int id) const {
        return id_to_name[id];
    }

    void build_csr(const std::vector<std::pair<int, int>>& temp_edges) {
        // 1. Deduplicate and store edges in packed format
        edge_set.clear();
        for (const auto& edge : temp_edges) {
            int u = edge.first;
            int v = edge.second;
            if (u == v || u < 0 || v < 0 || u >= num_nodes || v >= num_nodes) continue;
            if (u > v) std::swap(u, v);
            uint64_t packed = ((uint64_t)u << 32) | v;
            edge_set.insert(packed);
        }

        // 2. Count degrees for each node
        std::vector<int> degrees(num_nodes, 0);
        for (uint64_t packed : edge_set) {
            int u = packed >> 32;
            int v = packed & 0xFFFFFFFF;
            degrees[u]++;
            degrees[v]++;
        }

        // 3. Construct offsets array
        offsets.resize(num_nodes + 1, 0);
        offsets[0] = 0;
        for (int i = 0; i < num_nodes; ++i) {
            offsets[i + 1] = offsets[i] + degrees[i];
        }

        // 4. Construct contiguous edges array
        edges.resize(offsets[num_nodes], 0);
        std::vector<int> current_pos = offsets;
        for (uint64_t packed : edge_set) {
            int u = packed >> 32;
            int v = packed & 0xFFFFFFFF;
            edges[current_pos[u]++] = v;
            edges[current_pos[v]++] = u;
        }
    }

    bool are_friends(int u, int v) const {
        if (u == v) return true;
        if (u > v) std::swap(u, v);
        uint64_t packed = ((uint64_t)u << 32) | v;
        return edge_set.find(packed) != edge_set.end();
    }

    std::pair<const int*, const int*> get_neighbors(int u) const {
        if (u < 0 || u >= num_nodes) return {nullptr, nullptr};
        return { &edges[offsets[u]], &edges[offsets[u + 1]] };
    }

    int get_degree(int u) const {
        if (u < 0 || u >= num_nodes) return 0;
        return offsets[u + 1] - offsets[u];
    }
};

// ============================================================================
// GRAPH ALGORITHMS
// ============================================================================

// BFS to find the shortest path between start and end nodes
std::vector<int> find_shortest_path(const SocialGraph& graph, int start, int end) {
    if (start < 0 || start >= graph.num_nodes || end < 0 || end >= graph.num_nodes) return {};
    if (start == end) return {start};

    std::vector<int> parent(graph.num_nodes, -1);
    std::vector<bool> visited(graph.num_nodes, false);
    std::queue<int> q;

    visited[start] = true;
    q.push(start);

    bool found = false;
    while (!q.empty()) {
        int u = q.front();
        q.pop();

        if (u == end) {
            found = true;
            break;
        }

        auto neighbors = graph.get_neighbors(u);
        for (const int* vit = neighbors.first; vit != neighbors.second; ++vit) {
            int v = *vit;
            if (!visited[v]) {
                visited[v] = true;
                parent[v] = u;
                q.push(v);
            }
        }
    }

    if (!found) return {};

    std::vector<int> path;
    int curr = end;
    while (curr != -1) {
        path.push_back(curr);
        curr = parent[curr];
    }
    std::reverse(path.begin(), path.end());
    return path;
}

// 2-Hop neighborhood sweep (BFS depth 2) to recommend friends
std::vector<Recommendation> recommend_friends(const SocialGraph& graph, int u, int limit = 5) {
    if (u < 0 || u >= graph.num_nodes) return {};

    auto u_neighbors = graph.get_neighbors(u);
    std::vector<int> mutual_counts(graph.num_nodes, 0);
    std::vector<std::vector<int>> mutual_list(graph.num_nodes);
    std::vector<int> candidates;

    // Traverse to distance 1 (friends)
    for (const int* vit = u_neighbors.first; vit != u_neighbors.second; ++vit) {
        int v = *vit;
        
        // Traverse to distance 2 (friends-of-friends)
        auto v_neighbors = graph.get_neighbors(v);
        for (const int* wit = v_neighbors.first; wit != v_neighbors.second; ++wit) {
            int w = *wit;
            if (w == u) continue; // Skip target user
            if (graph.are_friends(u, w)) continue; // Skip if already friends

            if (mutual_counts[w] == 0) {
                candidates.push_back(w);
            }
            mutual_counts[w]++;
            mutual_list[w].push_back(v);
        }
    }

    std::vector<Recommendation> recs;
    recs.reserve(candidates.size());
    for (int w : candidates) {
        recs.push_back({w, mutual_counts[w], mutual_list[w]});
    }

    // Sort by: 1) mutual friends count (descending), 2) Username (ascending)
    std::sort(recs.begin(), recs.end(), [&](const Recommendation& a, const Recommendation& b) {
        if (a.mutual_friends_count != b.mutual_friends_count) {
            return a.mutual_friends_count > b.mutual_friends_count;
        }
        return graph.get_name(a.user_id) < graph.get_name(b.user_id);
    });

    // Edge Case: If we have fewer candidates than the limit (e.g. isolated node or small components),
    // fill in with globally popular users (highest degree) who are not the user and not already friends.
    if (recs.size() < (size_t)limit) {
        std::vector<std::pair<int, int>> popular_users;
        for (int i = 0; i < graph.num_nodes; ++i) {
            if (i == u) continue;
            if (graph.are_friends(u, i)) continue;
            if (mutual_counts[i] > 0) continue; // Already in recommendations

            popular_users.push_back({graph.get_degree(i), i});
        }

        std::sort(popular_users.begin(), popular_users.end(), [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
            return a.first > b.first;
        });

        for (const auto& pop : popular_users) {
            if (recs.size() >= (size_t)limit) break;
            recs.push_back({pop.second, 0, {}}); // 0 mutual friends (Global popular fallback)
        }
    }

    if (recs.size() > (size_t)limit) {
        recs.resize(limit);
    }

    return recs;
}

// ============================================================================
// SYNTHETIC SOCIAL GRAPH GENERATOR
// ============================================================================
// Generates a realistic scale-free/clustered social network with 1000+ nodes
// and 6000+ edges to showcase complexity and edge-case handling.
void generate_synthetic_data(const std::string& filename) {
    std::ofstream out(filename);
    if (!out.is_open()) {
        std::cerr << "Error: Could not create " << filename << "\n";
        return;
    }

    const int NUM_USERS = 1000;
    const int TARGET_EDGES = 6000;

    out << "# Users\n";
    for (int i = 0; i < NUM_USERS; ++i) {
        out << "User_" << i << "\n";
    }
    // Add special edge-case users
    out << "User_Isolated\n"; // 0 connections
    out << "User_OneFriend\n"; // 1 connection
    out << "\n";

    // Watts-Strogatz-like clustering (10 communities of 100 users)
    std::set<std::pair<int, int>> edge_set;
    std::mt19937 rng(1337); // Seed for reproducible results
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    std::uniform_int_distribution<int> user_dist(0, NUM_USERS - 1);

    const int COMMUNITY_SIZE = 100;
    const int NUM_COMMUNITIES = 10;

    // 1. Dense local communities (clique clusters)
    for (int c = 0; c < NUM_COMMUNITIES; ++c) {
        int start_idx = c * COMMUNITY_SIZE;
        for (int i = 0; i < COMMUNITY_SIZE; ++i) {
            for (int j = i + 1; j < COMMUNITY_SIZE; ++j) {
                int u = start_idx + i;
                int v = start_idx + j;
                // 8% connection probability within the same community
                if (dist(rng) < 0.08) {
                    edge_set.insert({u, v});
                }
            }
        }
    }

    // 2. Global random connections to satisfy target density & make it small-world
    while (edge_set.size() < TARGET_EDGES) {
        int u = user_dist(rng);
        int v = user_dist(rng);
        if (u == v) continue;
        if (u > v) std::swap(u, v);
        edge_set.insert({u, v});
    }

    out << "# Friendships\n";
    // Write generated graph connections
    for (const auto& edge : edge_set) {
        out << "User_" << edge.first << " User_" << edge.second << "\n";
    }
    
    // Connect User_OneFriend to User_0 (testing a path-based fallback recommendation)
    out << "User_OneFriend User_0\n";
    out << "\n";

    // 3. Recommendation Queries
    out << "# RecommendationRequests\n";
    out << "User_0\n";        // High degree node, normal recommendations
    out << "User_123\n";      // Community member
    out << "User_OneFriend\n"; // Node with only 1 friend (needs expansion to popular fallbacks)
    out << "User_Isolated\n";  // Node with 0 friends (needs pure popular fallbacks)
    out << "User_500\n";      // Another community boundary node
    out << "\n";

    out.close();
    std::cout << "[Generator] Generated synthetic social graph (" << NUM_USERS + 2 
              << " users, " << edge_set.size() + 1 << " friendships) in " << filename << "\n";
}

// ============================================================================
// PARSING SYSTEM
// ============================================================================
enum ParseState {
    NONE,
    USERS,
    FRIENDSHIPS,
    REQUESTS
};

void parse_input_file(const std::string& filename, SocialGraph& graph, std::vector<std::string>& requests) {
    std::ifstream in(filename);
    if (!in.is_open()) {
        std::cerr << "Error: Could not open " << filename << "\n";
        return;
    }

    std::string line;
    ParseState state = NONE;
    std::vector<std::pair<int, int>> temp_edges;

    while (std::getline(in, line)) {
        // Strip trailing/leading spaces and carriage returns
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || std::isspace(line.back()))) {
            line.pop_back();
        }
        size_t start = 0;
        while (start < line.size() && std::isspace(line[start])) {
            start++;
        }
        if (start > 0) {
            line = line.substr(start);
        }

        if (line.empty()) continue;

        // Header transitions
        if (line[0] == '#') {
            std::string lower = line;
            for (char& c : lower) c = std::tolower(c);

            if (lower.find("users") != std::string::npos) {
                state = USERS;
            } else if (lower.find("friendships") != std::string::npos || lower.find("connections") != std::string::npos) {
                state = FRIENDSHIPS;
            } else if (lower.find("requests") != std::string::npos || lower.find("recommendation") != std::string::npos) {
                state = REQUESTS;
            }
            continue;
        }

        if (state == USERS) {
            graph.add_user(line);
        } else if (state == FRIENDSHIPS) {
            std::stringstream ss(line);
            std::string u_name, v_name;
            if (ss >> u_name >> v_name) {
                graph.add_user(u_name);
                graph.add_user(v_name);
                temp_edges.push_back({graph.get_id(u_name), graph.get_id(v_name)});
            }
        } else if (state == REQUESTS) {
            requests.push_back(line);
        }
    }

    graph.build_csr(temp_edges);
}

// ============================================================================
// MEMORY PROFILING & STATISTICS
// ============================================================================
void run_memory_profiler(const SocialGraph& graph) {
    int N = graph.num_nodes;
    int E = graph.edge_set.size();

    // 1. Naive Adjacency representation: std::vector<std::vector<int>>
    // Header for outer vector: 24 bytes
    // For each of the N inner vectors:
    //   - Header: 24 bytes
    //   - Malloc chunk metadata overhead: 16 bytes
    //   - Capacity allocation (rounded up to next power of 2 for degree d_i)
    size_t naive_vector_bytes = 24 + N * (24 + 16);
    for (int i = 0; i < N; ++i) {
        int deg = graph.get_degree(i);
        // Find next power of 2 for capacity
        int cap = 1;
        while (cap < deg) cap *= 2;
        naive_vector_bytes += cap * sizeof(int);
    }

    // 2. Naive Map representation: std::unordered_map<std::string, std::vector<std::string>>
    // For N users:
    //   - Map bucket array: N * 8 bytes (pointers)
    //   - N Map nodes: each node has next pointer (8B), hash (8B), key (32B string), value (24B vector header) -> 72 bytes + 16B malloc header = 88 bytes.
    //   - Inner vectors: N * 24B header + N * 16B malloc header.
    //   - Inner vector string data: 2E * 1.5 (capacity multiplier) * (32B string + 16B malloc)
    size_t naive_map_bytes = N * 8 + N * (88 + 40);
    naive_map_bytes += 2 * E * 1.5 * (32 + 16); // Estimating string arrays on heap

    // 3. Our CSR representation:
    // offsets vector: 24B header + 16B malloc header + (N+1) * 4 bytes
    // edges vector: 24B header + 16B malloc header + 2E * 4 bytes
    size_t csr_bytes = (24 + 16 + (N + 1) * sizeof(int)) + (24 + 16 + 2 * E * sizeof(int));

    std::cout << "\n======================================================================\n";
    std::cout << "                 MEMORY OPTIMIZATION PROFILE REPORT                   \n";
    std::cout << "======================================================================\n";
    std::cout << "Graph Nodes (Users)       : " << N << "\n";
    std::cout << "Graph Edges (Friendships) : " << E << "\n";
    std::cout << "----------------------------------------------------------------------\n";
    std::cout << "1. Traditional Adjacency Map (std::unordered_map):   " << std::setw(8) << naive_map_bytes << " bytes\n";
    std::cout << "2. Standard Adjacency List (std::vector<vector<int>>):" << std::setw(8) << naive_vector_bytes << " bytes\n";
    std::cout << "3. Optimized CSR Adjacency List (Our implementation): " << std::setw(8) << csr_bytes << " bytes\n";
    std::cout << "----------------------------------------------------------------------\n";
    
    double savings_list = 100.0 * (1.0 - (double)csr_bytes / naive_vector_bytes);
    double savings_map = 100.0 * (1.0 - (double)csr_bytes / naive_map_bytes);

    std::cout << "Memory Saved vs Standard Vector List : " << std::fixed << std::setprecision(2) << savings_list << "%\n";
    std::cout << "Memory Saved vs Adjacency Map        : " << std::fixed << std::setprecision(2) << savings_map << "%\n";
    std::cout << "======================================================================\n\n";
}

// ============================================================================
// MAIN EXECUTION
// ============================================================================
int main() {
    // Optimize console streams
    std::ios_base::sync_with_stdio(false);
    std::cin.tie(NULL);

    std::string input_file = "input.txt";
    std::string output_file = "output.txt";

    // 1. Generate synthetic input file if it does not exist
    std::ifstream check_in(input_file);
    if (!check_in.good()) {
        std::cout << "[System] input.txt not found. Triggering synthetic generator...\n";
        generate_synthetic_data(input_file);
    } else {
        std::cout << "[System] input.txt found. Reading graph...\n";
        check_in.close();
    }

    SocialGraph graph;
    std::vector<std::string> requests;

    // 2. Parse input and compile graph in memory
    auto start_time = std::chrono::high_resolution_clock::now();
    parse_input_file(input_file, graph, requests);
    auto end_time = std::chrono::high_resolution_clock::now();
    
    std::chrono::duration<double, std::milli> parse_duration = end_time - start_time;
    std::cout << "[Loader] Graph compiled in " << parse_duration.count() << " ms.\n";

    // 3. Print memory statistics
    run_memory_profiler(graph);

    // 4. Process queries and write report
    std::ofstream out(output_file);
    if (!out.is_open()) {
        std::cerr << "Error: Could not open " << output_file << " for writing.\n";
        return 1;
    }

    out << "================================================================================\n";
    out << "                 GRAPH-BASED USER RECOMMENDATION REPORT                         \n";
    out << "================================================================================\n";
    out << "Graph Scale: " << graph.num_nodes << " users, " << graph.edge_set.size() << " friendships.\n";
    out << "Build performance: Compiled in " << std::fixed << std::setprecision(3) << parse_duration.count() << " ms.\n";
    out << "================================================================================\n\n";

    int query_count = 0;
    auto query_start = std::chrono::high_resolution_clock::now();

    for (const auto& request_name : requests) {
        int u_id = graph.get_id(request_name);
        if (u_id == -1) {
            out << "--------------------------------------------------------------------------------\n";
            out << "RECOMMENDATION FOR USER: " << request_name << " (Error: User not found in database)\n";
            out << "--------------------------------------------------------------------------------\n\n";
            continue;
        }

        query_count++;
        int degree = graph.get_degree(u_id);
        double centrality = 100.0 * (double)degree / (graph.num_nodes - 1);

        out << "--------------------------------------------------------------------------------\n";
        out << "RECOMMENDATION FOR USER: " << request_name << "\n";
        out << "--------------------------------------------------------------------------------\n";
        out << "Profile Metrics:\n";
        out << "  * Friend Count: " << degree << "\n";
        out << "  * Degree Centrality: " << std::fixed << std::setprecision(2) << centrality << "%\n\n";

        auto recommendations = recommend_friends(graph, u_id, 5);

        out << "Recommended Connections (Top 5):\n";
        if (recommendations.empty()) {
            out << "  (No recommendations available. Network is too sparse or disconnected.)\n";
        } else {
            int rank = 1;
            for (const auto& rec : recommendations) {
                std::string label = (rec.mutual_friends_count > 0) ? "" : " [Global Popularity Fallback]";
                out << "  " << rank++ << ". " << graph.get_name(rec.user_id) 
                    << " (Score: " << rec.mutual_friends_count << " mutual friends)" << label << "\n";

                if (rec.mutual_friends_count > 0) {
                    out << "     * Mutual friends: ";
                    for (size_t i = 0; i < rec.mutual_friends.size(); ++i) {
                        out << graph.get_name(rec.mutual_friends[i]);
                        if (i + 1 < rec.mutual_friends.size()) out << ", ";
                    }
                    out << "\n";
                }

                // Find shortest path to demonstrate BFS path mapping
                std::vector<int> path = find_shortest_path(graph, u_id, rec.user_id);
                out << "     * Connection Path: ";
                if (path.empty()) {
                    out << "(No path available - users are in disconnected components)\n\n";
                } else {
                    for (size_t i = 0; i < path.size(); ++i) {
                        out << graph.get_name(path[i]);
                        if (i + 1 < path.size()) out << " -> ";
                    }
                    out << "\n\n";
                }
            }
        }
        out << "\n";
    }

    auto query_end = std::chrono::high_resolution_clock::now();
    std::chrono::duration<double, std::milli> query_duration = query_end - query_start;
    double avg_query_time = query_count > 0 ? (query_duration.count() / query_count) : 0.0;

    out << "================================================================================\n";
    out << "                       PERFORMANCE BENCHMARK STATS                              \n";
    out << "================================================================================\n";
    out << "Total Queries Processed : " << query_count << "\n";
    out << "Total Querying Time     : " << std::fixed << std::setprecision(3) << query_duration.count() << " ms\n";
    out << "Average Time Per Query  : " << std::fixed << std::setprecision(5) << avg_query_time << " ms\n";
    out << "================================================================================\n";

    out.close();
    std::cout << "[Report] Finished writing recommendation reports to " << output_file << "\n";
    std::cout << "[Report] Average query speed: " << avg_query_time << " ms per user.\n";

    return 0;
}
