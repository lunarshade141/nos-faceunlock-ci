#include "TemplateStore.h"
#include <cmath>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

namespace nport::face {

TemplateStore::TemplateStore(std::string dir) : dir_(std::move(dir)) {}

std::string TemplateStore::pathFor(int32_t user_id, int32_t enrollment_id) const {
    return dir_ + "/u" + std::to_string(user_id) + "_id" + std::to_string(enrollment_id) + ".emb";
}

bool TemplateStore::save(int32_t user_id, const FaceTemplate& tpl) {
    mkdir(dir_.c_str(), 0700);
    std::string p = pathFor(user_id, tpl.enrollment_id);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    uint32_t dim = static_cast<uint32_t>(tpl.embedding.size());
    f.write(reinterpret_cast<const char*>(&tpl.enrollment_id), sizeof(tpl.enrollment_id));
    f.write(reinterpret_cast<const char*>(&dim), sizeof(dim));
    if (dim > 0) {
        f.write(reinterpret_cast<const char*>(tpl.embedding.data()),
                static_cast<std::streamsize>(dim * sizeof(float)));
    }
    chmod(p.c_str(), 0600);
    return f.good();
}

std::vector<FaceTemplate> TemplateStore::loadAll(int32_t user_id) const {
    std::vector<FaceTemplate> out;
    DIR* d = opendir(dir_.c_str());
    if (!d) return out;
    std::string prefix = "u" + std::to_string(user_id) + "_id";
    while (dirent* ent = readdir(d)) {
        std::string name(ent->d_name);
        if (name.rfind(prefix, 0) != 0 || name.size() < 5 || name.substr(name.size() - 4) != ".emb") continue;
        std::ifstream f(dir_ + "/" + name, std::ios::binary);
        if (!f) continue;
        FaceTemplate tpl;
        uint32_t dim = 0;
        f.read(reinterpret_cast<char*>(&tpl.enrollment_id), sizeof(tpl.enrollment_id));
        f.read(reinterpret_cast<char*>(&dim), sizeof(dim));
        if (!f || dim == 0 || dim > 4096) continue;
        tpl.embedding.resize(dim);
        f.read(reinterpret_cast<char*>(tpl.embedding.data()),
               static_cast<std::streamsize>(dim * sizeof(float)));
        if (f) out.push_back(std::move(tpl));
    }
    closedir(d);
    return out;
}

std::vector<int32_t> TemplateStore::listIds(int32_t user_id) const {
    std::vector<int32_t> ids;
    for (const auto& t : loadAll(user_id)) ids.push_back(t.enrollment_id);
    return ids;
}

bool TemplateStore::remove(int32_t user_id, int32_t enrollment_id) {
    return unlink(pathFor(user_id, enrollment_id).c_str()) == 0;
}

float TemplateStore::cosineSimilarity(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return -1.0f;
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * static_cast<double>(b[i]);
        na  += static_cast<double>(a[i]) * static_cast<double>(a[i]);
        nb  += static_cast<double>(b[i]) * static_cast<double>(b[i]);
    }
    if (na <= 0.0 || nb <= 0.0) return -1.0f;
    return static_cast<float>(dot / (std::sqrt(na) * std::sqrt(nb)));
}

}  // namespace nport::face
