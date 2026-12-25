#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nport::face {

// Local-only embedding template store (NEVER stores raw face images, NEVER uses network).
struct FaceTemplate {
    int32_t enrollment_id = -1;
    std::vector<float> embedding;
};

class TemplateStore {
public:
    explicit TemplateStore(std::string dir = "/data/misc/face_sense");

    bool save(int32_t user_id, const FaceTemplate& tpl);
    std::vector<FaceTemplate> loadAll(int32_t user_id) const;
    std::vector<int32_t> listIds(int32_t user_id) const;
    bool remove(int32_t user_id, int32_t enrollment_id);

    static float cosineSimilarity(const std::vector<float>& a, const std::vector<float>& b);

private:
    std::string dir_;
    std::string pathFor(int32_t user_id, int32_t enrollment_id) const;
};

}  // namespace nport::face
