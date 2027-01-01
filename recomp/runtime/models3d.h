// Replacement models for the fighters: a smooth, bending model with full-colour textures, drawn by the Enhanced
// renderer (hd3d.cpp) in place of the fighter's rigid parts and moved by them. Picture only: the game neither knows
// nor is changed. The files (models/*.hnm beside the exe) are made by the player with tools/models/import_model.py
// from models they own; none come with the project.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

// The parts every fighter has. In the games' own meshes each part's origin is its joint, and with no part turned the
// figure stands upright, arms down: X ahead, Y up, Z to his left (a left-handed frame), 32768 units = 1.
enum ModelBone { MB_HIPS, MB_CHEST, MB_UARM_L, MB_FARM_L, MB_HAND_L, MB_HEAD, MB_UARM_R, MB_FARM_R, MB_HAND_R,
                 MB_THIGH_L, MB_SHIN_L, MB_FOOT_L, MB_THIGH_R, MB_SHIN_R, MB_FOOT_R,
                 MB_SWORD, MB_SCABBARD, MB_CHARM,                    // what he carries, placed by the parts that show it
                 MB_SHOULDER_L, MB_SHOULDER_R,                       // the model's own: between the chest and the upper arm
                 MB_HAIR_1, MB_HAIR_10 = MB_HAIR_1 + 9,               // hair, tails and sashes, where the game moves them itself (5 in files before "HNM7")
                 MB_COUNT, MB_BODY = MB_SWORD };
extern const int k_model_parent[MB_COUNT];

struct ModelVert {
    float p[3], n[3];                 // in the upright pose, in the games' units (1.0 = 32768)
                                      // (n shorter than 0.83: skin that goes on into the next part: no line between them, and
                                      // the shorter the closer they are, down to 0.3, where both have the same tone)
    float uv[2];
    uint8_t bone[4], weight[4];       // weights add up to 255
};
struct ModelSection { uint32_t first, count; int32_t tex; uint32_t flags; };    // flags: 1 = holes where alpha < 0.5; 16: hair that is the head's, though a part of its own; 32: a drawn model's, though painted; 64: one-sided; bits 8-15: only with
                                                                                 // hand n - 64 at his left wrist, n - 160 at his right, or (1-48)
                                                                                 // expression n - 1, or hips of shape n - 49 (49-63; 0 = always); 2 = drawn: flat colours,
                                                                                 // alpha: how much lighter or darker than the light has it; bits 24-28: looks 49-63 are this bone's shapes (bone + 1; 0: the hips'); bits 16-18: seen only from
                                                                                 // ahead on his left (1) or right (3), from the side (2),
                                                                                 // from anywhere on his left (4) or right (5), from the side on his left (6) or right (7)
enum { MODEL_AREAS = 16 };        // (12 in files before "HNM6")
struct ModelTex { uint32_t w, h; std::vector<uint8_t> rgba;
                  uint32_t aw = 0, ah = 0; std::vector<uint8_t> area[MODEL_AREAS / 4]; };       // how far each texel belongs to each area (4 to a texel; or none)
// Areas of the picture that follow the game's palette (skin, the clothes' light and dark, wraps, sash, gold, hilt, gourd, scabbard, cords, hair, eyes; a fighter's own table may use them for something else): which
// of the fighter's 256 colours, and their mean when the picture is right as it is. One set for each of the game's versions of him.
struct ModelColours { uint8_t lo[MODEL_AREAS], hi[MODEL_AREAS]; float home[MODEL_AREAS][3]; };
struct ModelProp { uint8_t bone; float at[4][3]; };    // rows X, Y, Z, place, in the part's own frame
struct ModelPart { uint8_t bone, kind, face, set; std::vector<ModelProp> props; };    // face: which expression a head part has, or which hand it is, or which shape of the hips
                                                 // kind: 5 as 2, though the game leaves it unlit; 0 replaced, 1 a hand (keep what it holds; either side), 2 hidden, no bone,
                                                 // 3 replaced, but keep what is loose from it (the scabbard at the hips), 4 a hand, wholly replaced
// His loose clothes and hair (cloth3d.cpp): nets of points, in the upright pose, in game units (32768 = 1).
struct ClothPoint {
    float p[3], n[3];                 // n: the way out of the clothes
    uint8_t bone[4], weight[4];
    float limit;                      // how far it may be from where the body takes it (0: not at all)
    float inner;                      // and how far inwards of the cloth's own surface there
    float stiff, drag;                // how strongly it is drawn back there, and how much the air slows it (1 / second)
    uint32_t hits;                    // the kinds of body parts it can't get into (bits 0-7); bits 8-11: its layer, which
                                      // lies over the points of the lower ones (0: none); bits 12-15: drawn as if so many layers
                                      // higher; bit 16: n is the way up instead, when it hangs still; bit 17: strict - never
                                      // inside a ClothShape of those kinds, wherever the game puts it, and it falls only as the
                                      // game makes it; bit 18: drawn no nearer than it is;
                                      // bit 19: gives way to a raised thigh, and hangs on between the legs;
                                      // bits 20-23: only while the hips have shape n - 1 (0: always)
};
struct ClothEdge { uint16_t a, b; float len, soft; };       // soft: 0 = doesn't stretch
struct ClothBody { uint32_t bone; float a[3], b[3], ra, rb; uint32_t kind; };      // a round body part from a to b
// A body part as it is, in the upright pose: how far its skin is from an upright line through it, all round and from bottom to top.
enum { SHAPE_ROWS = 24, SHAPE_WAYS = 32 };
struct ClothShape { uint32_t bone, kind; float x, z, low, high, r[SHAPE_ROWS][SHAPE_WAYS]; };
// The skin of what the strict cloths lie on, as it is drawn (bent softly at the hips and knees, as no ClothShape is).
struct ClothSkin { float p[3], n[3]; uint8_t bone[4], weight[4]; uint32_t kind; };
struct ClothBind { uint16_t at[4]; uint8_t w[4]; };         // the points a vertex goes by (weights add up to 255, or all 0)
struct Model {
    std::string name;
    bool beast = false;                              // an animal (sections' flag 128): its bones are its own, not a fighter's, and every one is sent
    bool drawn = false;                              // made for cel shading (sections' flag 2)
    std::unordered_map<uint32_t, ModelPart> parts;   // polygon-ROM offset of a mesh -> what it is (this game's only)
    float joint[MB_COUNT][3];                        // (0 for what he carries: it has its own frame)
    float grip[2][2][3];                             // left, right hand: a point and the way (to the index finger) of the hilt its
                                                     // fingers close around, from the hand's joint (0: none)
    float arm[2][3];                                 // left, right upper arm: the way it points in the pose the model was made in (0: no shoulders)
    struct Between { uint8_t bone, a, b, pad; float f; };                             // a bone of the model's own at the joint of b, turned that far
    std::vector<Between> between;                    // from a's way to b's: clothes that go on over a joint bend round it ("BETW" at the end)
    int8_t parent[MB_COUNT];                         // which bone each hangs from (-1: none, -2: not known)
    float seat[2][3];                                // and how far its shoulder joint is from the game's, in the chest's frame
    std::vector<ModelVert> verts;
    std::vector<uint32_t> idx;
    std::vector<ModelSection> sections;
    std::vector<ModelTex> tex;
    uint32_t looks = 1;                              // the pictures come once for each of the first `colours`, one set after the other
    std::vector<std::array<float, 3>> skin;                             // the mean colour of the light half of the skin in its pictures
    std::vector<ModelColours> colours;               // (ModelPart::set - 1)
    std::vector<uint8_t> ramps;                      // 256 colours (RGB) for each of these, if the file has them ("RAMP" at its end)
    uint32_t leather = 0, silk = 0;                  // and which are polished leather, which silk ("LEAT", "SILK")
    uint32_t metal = 0;                              // which of the areas are metal (bits; "METL" at the end)
    std::vector<ClothPoint> cloth;                   // (none in files before "HNM5")
    std::vector<ClothEdge> cloth_edges;
    std::vector<uint16_t> cloth_tris;
    std::vector<ClothBody> cloth_bodies;
    std::vector<ClothShape> cloth_shapes;
    std::vector<float> cloth_room;                   // for each point and shape: how far from it the point must stay (standing, some are nearer)
    std::vector<float> cloth_wide;                   // the widest place of each shape
    std::vector<ClothSkin> cloth_skin;               // from the body's vertices, a few units apart
    std::vector<float> cloth_lie;                    // how far each point must stay from it
    struct Under { uint32_t point; uint16_t at; float gap; };
    std::vector<Under> cloth_under;                  // the points of lower layers near each point, and how far it is over them (sorted by point)
    std::vector<ClothBind> cloth_bind;               // one for each of verts
};
// A model as it stands in one picture.
struct ModelPose {
    const Model* model;
    size_t at;                        // drawn before this triangle of the picture (video3d_hd_tris)
    uint32_t have;                    // which bones the game sent (bit = ModelBone)
    float bone[MB_COUNT][4][3];       // rows X, Y, Z, place: from the bone's own frame to the camera's
    float src[MB_COUNT][3];           // the place of the game's part that each came with
    float proj[16], offx, offy;       // as video3d.cpp projects
    int clip[4];                      // left, top, right, bottom
    float centre[3], to[3];           // the fighter's own light (cel shading)
    float light_max;
    int who;
    int hips;                         // which of the hips' shapes (ModelPart)
    uint8_t shape[MB_COUNT];          // and of every other part's (arms and feet that grow in some moves)
    int face, hand[2];                // his expression, and which hand is at the left and right wrist (ModelPart)
    float pal[3], pal_ref[3];         // the mean colour of his palette now, and as it usually is: burning, frozen, flashing...
    int set;                          // ModelPart
    uint32_t tris, seen_through;      // how many of the game's triangles he came as, and how many of them half see-through (Yuga's spirit)
    float view[3][3], eye[3];         // from the world (Y up, game units) to the camera, and the camera's place in it
    bool world;                       // whether they are known
    const float* drift;               // where the cloth is by now: for each ClothPoint 4 floats, camera units; then as many for its normal's
                                      // turn. nullptr: as the body takes it
    float keep[MODEL_AREAS][3], hue[MODEL_AREAS][3], lift[MODEL_AREAS][3];      // each area's colour is the picture's * keep + its brightest channel * hue
};

void models3d_load(const char* game);                 // reads models/*.hnm
bool models3d_any();
void models3d_give_up();                              // the graphics card can't draw them: back to the game's own fighters
const Model* models3d_find(uint32_t rom, const ModelPart** part, bool drawn, int who);      // drawn: that kind first, if there are both
// Undo the games' rounding of every joint to whole units (which shakes) in the pictures' figures. Before models3d_complete.
void models3d_steady(std::vector<ModelPose>& poses, uint32_t frame);
// Fill in the bones the game didn't send from those it did. false: too little to draw.
bool models3d_complete(ModelPose& p);
// Of a mesh's triangles (9 floats each), which to go on drawing as they are.
std::vector<uint8_t> models3d_keep(const std::vector<float>& tris, int kind);

const ModelPose* video3d_hd_models(size_t* count);    // the last snapshot's (hd3d.h)
