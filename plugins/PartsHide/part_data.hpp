// Generated from AzurLua PartsHide names_zh.lua / mask_l1.txt / mask_l2.txt / editor.lua labels.
// Chinese strings below are game/bone-name display data, written as \u escapes.
#pragma once
#include <array>
#include <string_view>
namespace partshide::data {
struct Word { std::string_view key; std::string_view zh; };
inline constexpr Word kDirections[] = {
    {"left", "\u5DE6\u4FA7"},
    {"right", "\u53F3\u4FA7"},
    {"mid", "\u4E2D\u592E"},
    {"middle", "\u4E2D\u592E"},
    {"center", "\u4E2D\u592E"},
    {"centre", "\u4E2D\u592E"},
    {"front", "\u524D\u4FA7"},
    {"back", "\u540E\u4FA7"},
    {"rear", "\u540E\u4FA7"},
    {"upper", "\u4E0A\u90E8"},
    {"lower", "\u4E0B\u90E8"},
    {"up", "\u4E0A\u90E8"},
    {"down", "\u4E0B\u90E8"},
    {"inner", "\u5185\u4FA7"},
    {"outer", "\u5916\u4FA7"},
    {"side", "\u4FA7\u9762"},
    {"top", "\u9876\u90E8"},
    {"bottom", "\u5E95\u90E8"},
    {"l", "\u5DE6\u4FA7"},
    {"r", "\u53F3\u4FA7"},
};
inline constexpr Word kNouns[] = {
    {"hair", "\u53D1\u675F"},
    {"ear", "\u8033\u6735"},
    {"ears", "\u8033\u6735"},
    {"tail", "\u5C3E\u5DF4"},
    {"weiba", "\u5C3E\u5DF4"},
    {"ribbon", "\u98D8\u5E26"},
    {"skirt", "\u88D9\u6446"},
    {"dress", "\u88D9\u88C5"},
    {"cloth", "\u670D\u88C5"},
    {"clothes", "\u670D\u88C5"},
    {"cape", "\u62AB\u98CE"},
    {"bow", "\u8774\u8776\u7ED3"},
    {"belt", "\u8170\u5E26"},
    {"sleeve", "\u8896\u5B50"},
    {"accessory", "\u914D\u9970"},
    {"accessories", "\u914D\u9970"},
    {"pendant", "\u540A\u9970"},
    {"wing", "\u7FC5\u8180"},
    {"wings", "\u7FC5\u8180"},
    {"hat", "\u5E3D\u9970"},
    {"head", "\u5934\u90E8"},
    {"face", "\u8138\u90E8"},
    {"body", "\u8EAB\u4F53"},
    {"eye", "\u773C\u775B"},
    {"eyes", "\u773C\u775B"},
    {"eyebrow", "\u7709\u6BDB"},
    {"eyelash", "\u776B\u6BDB"},
    {"eyelashes", "\u776B\u6BDB"},
    {"eyeball", "\u773C\u7403"},
    {"teeth", "\u7259\u9F7F"},
    {"tooth", "\u7259\u9F7F"},
    {"tongue", "\u820C\u5934"},
    {"mouth", "\u5634\u90E8"},
    {"lip", "\u5634\u5507"},
    {"neck", "\u9888\u90E8"},
    {"shoulder", "\u80A9\u90E8"},
    {"arm", "\u624B\u81C2"},
    {"hand", "\u624B\u90E8"},
    {"finger", "\u624B\u6307"},
    {"wrist", "\u624B\u8155"},
    {"elbow", "\u8098\u90E8"},
    {"chest", "\u80F8\u90E8"},
    {"breast", "\u80F8\u90E8"},
    {"spine", "\u80CC\u90E8"},
    {"waist", "\u8170\u90E8"},
    {"hip", "\u81C0\u90E8"},
    {"hips", "\u81C0\u90E8"},
    {"pelvis", "\u9ACB\u90E8"},
    {"leg", "\u817F\u90E8"},
    {"thigh", "\u5927\u817F"},
    {"knee", "\u819D\u90E8"},
    {"calf", "\u5C0F\u817F"},
    {"ankle", "\u811A\u8E1D"},
    {"foot", "\u811A\u90E8"},
    {"feet", "\u811A\u90E8"},
    {"toe", "\u811A\u8DBE"},
    {"shoe", "\u978B\u9970"},
    {"shoes", "\u978B\u9970"},
    {"boot", "\u9774\u5B50"},
    {"stocking", "\u957F\u889C"},
    {"sock", "\u889C\u5B50"},
    {"armor", "\u62A4\u7532"},
    {"glove", "\u624B\u5957"},
    {"collar", "\u9886\u9970"},
    {"tie", "\u9886\u5E26"},
    {"button", "\u7EBD\u6263"},
    {"chain", "\u94FE\u9970"},
    {"rope", "\u7EF3\u9970"},
    {"string", "\u7EC6\u7EF3"},
    {"strap", "\u7ED1\u5E26"},
    {"bag", "\u5305\u9970"},
    {"pouch", "\u8170\u5305"},
    {"flower", "\u82B1\u9970"},
    {"feather", "\u7FBD\u9970"},
    {"horn", "\u89D2\u9970"},
    {"mask", "\u9762\u9970"},
    {"crown", "\u51A0\u9970"},
    {"ring", "\u73AF\u9970"},
    {"weapon", "\u6B66\u5668"},
    {"sword", "\u5251"},
    {"blade", "\u5200\u5203"},
    {"staff", "\u6CD5\u6756"},
    {"gun", "\u67AA\u68B0"},
    {"shield", "\u76FE\u724C"},
    {"book", "\u4E66\u672C"},
    {"lantern", "\u706F\u9970"},
    {"umbrella", "\u4F1E"},
    {"bell", "\u94C3\u94DB"},
    {"deco", "\u88C5\u9970"},
    {"decoration", "\u88C5\u9970"},
    {"metal", "\u91D1\u5C5E\u9970\u4EF6"},
    {"fur", "\u7ED2\u6BDB"},
    {"fluff", "\u7ED2\u6BDB"},
    {"clothtrans", "\u670D\u88C5\u914D\u4EF6"},
    {"clothtail", "\u8863\u6446"},
    {"trans", "\u914D\u4EF6"},
    {"hairpin", "\u53D1\u7C2A"},
    {"hairclip", "\u53D1\u5939"},
    {"braid", "\u53D1\u8FAB"},
    {"bang", "\u5218\u6D77"},
    {"bangs", "\u5218\u6D77"},
    {"ponytail", "\u9A6C\u5C3E"},
    {"curl", "\u5377\u53D1"},
    {"ribbonarm", "\u8896\u53E3\u98D8\u5E26"},
    {"frill", "\u8377\u53F6\u8FB9"},
    {"ruffle", "\u8936\u8FB9"},
    {"veil", "\u9762\u7EB1"},
    {"scarf", "\u56F4\u5DFE"},
    {"ribbonback", "\u540E\u4FA7\u98D8\u5E26"},
    {"ribbonfront", "\u524D\u4FA7\u98D8\u5E26"},
};
inline constexpr Word kIgnored[] = {
    {"mesh", ""},
    {"mat", ""},
    {"material", ""},
    {"bone", ""},
    {"joint", ""},
    {"root", ""},
    {"endbone", ""},
    {"nub", ""},
    {"bip", ""},
    {"j", ""},
    {"dummy", ""},
    {"pre", ""},
    {"ctrl", ""},
    {"control", ""},
    {"phys", ""},
    {"physics", ""},
    {"dynamic", ""},
    {"jiggle", ""},
    {"spring", ""},
    {"bind", ""},
    {"endnode", ""},
    {"def", ""},
};
inline constexpr const char* kWords[] = {
    "accessories",
    "ribbonfront",
    "clothtrans",
    "decoration",
    "ribbonback",
    "accessory",
    "clothtail",
    "eyelashes",
    "ribbonarm",
    "hairclip",
    "ponytail",
    "shoulder",
    "stocking",
    "umbrella",
    "clothes",
    "eyeball",
    "eyebrow",
    "eyelash",
    "feather",
    "hairpin",
    "lantern",
    "pendant",
    "bottom",
    "breast",
    "button",
    "center",
    "centre",
    "collar",
    "finger",
    "flower",
    "middle",
    "pelvis",
    "ribbon",
    "ruffle",
    "shield",
    "sleeve",
    "string",
    "tongue",
    "weapon",
    "ankle",
    "armor",
    "bangs",
    "blade",
    "braid",
    "chain",
    "chest",
    "cloth",
    "crown",
    "dress",
    "elbow",
    "fluff",
    "frill",
    "front",
    "glove",
    "inner",
    "lower",
    "metal",
    "mouth",
    "outer",
    "pouch",
    "right",
    "scarf",
    "shoes",
    "skirt",
    "spine",
    "staff",
    "strap",
    "sword",
    "teeth",
    "thigh",
    "tooth",
    "trans",
    "upper",
    "waist",
    "weiba",
    "wings",
    "wrist",
    "back",
    "bang",
    "base",
    "bell",
    "belt",
    "body",
    "book",
    "boot",
    "calf",
    "cape",
    "curl",
    "deco",
    "down",
    "ears",
    "eyes",
    "face",
    "feet",
    "foot",
    "hair",
    "hand",
    "head",
    "hips",
    "horn",
    "knee",
    "left",
    "main",
    "mask",
    "neck",
    "rear",
    "ring",
    "rope",
    "shoe",
    "side",
    "sock",
    "tail",
    "veil",
    "wing",
    "all",
    "arm",
    "bag",
    "bow",
    "ear",
    "end",
    "eye",
    "fur",
    "gun",
    "hat",
    "hip",
    "leg",
    "lip",
    "mid",
    "tie",
    "toe",
    "top",
    "up",
};
inline constexpr Word kLegacyLabels[] = {
    {"ears_top", "\u4E0A\u65B9\u957F\u5047\u5154\u8033"},
    {"ears_side", "\u4E24\u4FA7\u771F\u5154\u8033"},
    {"tail", "\u5154\u5B50\u5C3E\u5DF4"},
    {"hairback", "\u540E\u53D1\u98D8\u5E26"},
    {"hairfront", "\u524D\u53D1\u98D8\u5E26"},
    {"ribbon_a", "\u8170\u4FA7\u98D8\u5E26 A"},
    {"ribbon_bc", "\u8170\u540E\u98D8\u5E26 B/C"},
    {"ribbon_defg", "\u80F8\u524D\u80CC\u540E\u98D8\u5E26 D/E/F/G"},
    {"ribbon_h", "\u8377\u53F6\u8FB9 H"},
    {"ribbon_arm", "\u8896\u53E3\u98D8\u5E26"},
    {"midribbon", "\u4E3B\u98D8\u5E26"},
    {"shoes", "\u978B\u9970"},
    {"head_deco", "\u5934\u9970"},
    {"neck_deco", "\u9888\u90E8\u88C5\u9970"},
    {"waist_hips", "\u9ACB\u90E8\u88C5\u9970"},
    {"waist_low", "\u8179\u90E8\u88C5\u9970"},
    {"waist_breast", "\u80F8\u90E8\u5185\u4FA7\u88C5\u9970"},
    {"shoulder_deco", "\u80A9\u90E8\u8377\u53F6\u8FB9"},
    {"foot_deco", "\u811A\u90E8\u88C5\u9970"},
};
inline constexpr const char* kLegacyGroups[] = {
    "ears_top",
    "ears_side",
    "tail",
    "hairback",
    "hairfront",
    "ribbon_a",
    "ribbon_bc",
    "ribbon_defg",
    "ribbon_h",
    "ribbon_arm",
    "midribbon",
    "shoes",
    "head_deco",
    "neck_deco",
    "waist_hips",
    "waist_low",
    "waist_breast",
    "shoulder_deco",
    "foot_deco",
};
inline constexpr const char* kMaskL1 = R"MASK1(
#tri 22942
ribbon_arm 18280-19383
midribbon 7633-7800,8493-8528,17723-17914,20209-20328,21560-21679
ribbon_h 705-888,1629-1824,2707-2918,7981-8492
ribbon_defg 3159-3230,4467-4682,6346-6561,7113-7380,21096-21167
ribbon_bc 2229-2380,3638-3651,3981-4206,5517-5530,5860-6085,11125-12070,20968-21095,21714-21791,22012-22023,22264-22275
ribbon_a 601-704,1957-2228,10657-11124
shoes 8705-9856,17675-17706,22634-22941
foot_deco 3554-3637,3668-3751,4207-4466,5433-5516,5547-5630,6086-6345
ears_top 2919-2936,2967-3158,8529-8704,12275-13366,17915-17916,20729-20736,21168-21171,21244-21247
ears_side 0-238,3327-3472,5206-5351,13367-16170,17917-18155,19897-20208,21248-21559
hairback 1269-1628,2381-2444,3652-3667,3752-3980,4683-5109,5531-5546,5631-5859,6562-6907,7032-7112,9857-10656,20329-20664,20784-20967,21792-22011,22024-22263,22276-22443
hairfront 6908-7031,18156-18279
tail 16171-16184
neck_deco 239-600,2937-2966,7381-7632,17707-17722,21172-21243,22444-22633
head_deco 889-1268,1825-1956,3231-3326,3473-3553,5110-5205,5352-5432
waist_hips 2474-2500,16979-16990,17027-17338,17375-17674,19413-19439,21680-21713
waist_low 2445-2473,2501-2706,7801-7980,16991-17026,17339-17374,19384-19412,19440-19645
waist_breast 12071-12274,19646-19896,20737-20783
shoulder_deco 16185-16978,20665-20728
)MASK1";
inline constexpr const char* kMaskL2 = R"MASK2(
#tri 3294
ribbon_arm 
midribbon 
ribbon_h 
ribbon_defg 2958-3293
ribbon_bc 
ribbon_a 
shoes 
foot_deco 
ears_top 
ears_side 
hairback 
hairfront 
tail 2-549
neck_deco 
head_deco 0-1,550-2957
waist_hips 
waist_low 
waist_breast 
shoulder_deco 
)MASK2";
inline constexpr const char* kZhMain = "\u4E3B\u4F53";
inline constexpr const char* kZhOther = "\u5176\u4ED6\u90E8\u4EF6";
inline constexpr const char* kZhNumberPrefix = "\uFF08\u7F16\u53F7 ";
inline constexpr const char* kZhCloseParen = "\uFF09";
inline constexpr const char* kZhOverallSuffix = "\uFF08\u6574\u4F53\uFF09";
inline constexpr const char* kZhDot = " \u00B7 ";
inline constexpr const char* kZhLeft = "\u5DE6\u4FA7";
inline constexpr const char* kZhRight = "\u53F3\u4FA7";
inline constexpr const char* kZhBoth = "\u4E24\u4FA7";
inline constexpr const char* kZhCloth = "\u670D\u88C5";
inline constexpr const char* kZhArm = "\u624B\u81C2";
inline constexpr const char* kZhWholeSuffix = "\uFF08\u6574\u4F53\uFF09";
inline constexpr const char* kZhOpenParen = "\uFF08";
inline constexpr const char* kZhPresetDefaultPrefix = "\u9884\u8BBE ";
inline constexpr const char* kZhHair = "\u5934\u53D1";
inline constexpr const char* kZhFace = "\u8138\u90E8";
inline constexpr const char* kZhBody = "\u8EAB\u4F53";
inline constexpr const char* kZhEyebrow = "\u7709\u6BDB";
inline constexpr const char* kZhEye = "\u773C\u775B";
inline constexpr const char* kZhHead = "\u5934\u90E8";
inline constexpr const char* kZhWeapon = "\u6B66\u5668";
inline constexpr const char* kZhTeeth = "\u7259\u9F7F";
inline constexpr const char* kZhTongue = "\u820C\u5934";
inline constexpr const char* kZhMaterial = "\u6750\u8D28 ";
} // namespace partshide::data
