// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Single layout contract for the native offline PNG and the website bundle.
// The deployed client gets only these constants. No script or downloaded
// template is evaluated by the plug-in. Rectangles are x, y, w, h in points.
// Text may add pixel size and justification (0 left, 1 middle, 2 end).
// Visual references selected for the daily rankings:
// B1 wuwa.build/leaderboards/1108, B2 akasha.cv/leaderboards/1000014900/
// B3 forum.gamer.com.tw/C.php?bsn=74934&page=21&snA=9098
// B4 celestia.cv/zh/leaderboards/cv
// See journal_portable.hpp for the MIT showcase/record template credits.
// The six-axis chart uses the geometry of Lucian UX/UI #154, MIT, 2026 Seokwoooo.
// Owner panels adapt the player's 2 Jan landscape and square examples.
// Tone ramps from Material Color Utilities HCT. Each row contains a sample,
// background endpoints, tile, edge, accent, secondary and high-contrast ink.
// No character registry, image, font file or game database is packaged.
namespace skd_export {
inline constexpr char ScoreTemplates[] = R"layout({
  "artTones":{"101003":10,"101007":11,"101008":12,"101010":13,"101014":14,"102001":15,"103002":16,"104001":17,"107001":18,"107002":19,"107003":20,"108001":21,"108002":22,"108003":23,"108005":24,"109001":25,"109002":26,"111001":27,"112001":28,"112002":29,"199001":30,"199002":31,"199003":32,"199008":33,"7500002":34,"7500003":35,"7500004":36,"7500023":37,"7500024":38,"7500025":39,"7500035":40,"7500037":41,"7500038":42,"7500039":43,"7500040":44,"7500041":45,"7500042":46,"7500046":47,"7500047":48,"7500048":49,"7500057":50,"7500066":51,"7500067":52,"7500068":53,"7500093":54,"7500120":55,"7500132":56,"7500133":57,"7500134":58,"7500156":59,"7500157":60,"7500158":61,"7500186":62,"7500187":63,"7500206":64,"7500213":65,"7500220":66,"7500231":67,"7500304":68,"7500305":69,"7500306":70,"7500313":71,"7500360":72,"7500573":73,"7500574":74,"7500575":75},
  "scale":2,
  "tones":[
    ["a3c3d0","122931","355d6a","112228","799ead","a3d3e6","cddde4","f5fafd"],
    ["ff6364","390508","812024","3d1011","eb7573","ffbbb8","ffcfcc","fff8f7"],
    ["ff9537","3e1d00","884600","351800","e0812b","ffbf8f","fcd2b5","fff8f5"],
    ["ce8556","2e1100","6c360d","331907","ce885b","ffbe97","fdd1b8","fff8f5"],
    ["9ed948","192b00","3e6100","142400","7ba53d","a5dd56","d2dfbb","f9faef"],
    ["59d7d4","002b2a","006260","002424","2ba9a6","41e1de","c0e0df","f4fbf9"],
    ["60bbff","002841","005c8c","002237","499fdd","9ed1ff","c9dcf0","f7f9ff"],
    ["708bff","02134d","1e3a9f","121c46","7d93f4","c0c9ff","d5d8f4","fbf8ff"],
    ["e2ca2a","2c2600","635700","252000","ad9900","e6cc07","e4dab0","fff9eb"],
    ["8e65da","220a47","532c95","261742","a986eb","d8c2ff","e2d5f2","fef7ff"],
    ["781724","39040b","811f2b","3d1014","eb747a","ffbbbc","ffcece","fff8f7"],
    ["df4638","390604","80221a","3d110c","eb7667","ffbcb2","ffcfc8","fff8f7"],
    ["746a6e","27131f","5d394e","2b1b24","b78ca3","f3bcda","edd3df","fff8f8"],
    ["e5b0d3","351e2f","744a68","2c1a27","b98baa","f7bae2","eed2e2","fff7f9"],
    ["9786b3","1e152c","4c3d65","231c2e","a291bc","d8c3fa","e1d6ec","fef7ff"],
    ["4577a2","001b2f","074870","0b2133","709dc7","a1d1ff","cadcf1","f7f9ff"],
    ["ea1e18","390603","802219","3d110c","eb7666","ffbcb2","ffcfc8","fff8f7"],
    ["e63539","390506","812121","3d110f","eb756f","ffbbb6","ffcfcb","fff8f7"],
    ["d1ab73","332308","6f5223","2a1d09","b59360","f1c583","edd7ba","fff8f3"],
    ["d19d7e","372012","774e33","2d1b10","be8e71","fdbf99","f3d4c4","fff8f5"],
    ["4668e0","00134d","1a3b9f","111c46","7b93f4","bfcaff","d5d9f4","faf8ff"],
    ["9f3428","390603","802219","3d110c","eb7666","ffbcb2","ffcfc8","fff8f6"],
    ["d88aa3","2f0e1b","6d3047","331720","cc839b","ffb9ce","facfda","fff8f8"],
    ["ac7296","2b1022","653454","2f1827","c187aa","ffb6e2","f3d1e2","fff8f9"],
    ["945a52","2d120e","69362f","311916","c88980","ffbcb2","f8d1cc","fff8f7"],
    ["665c83","1c162b","483f64","211d2d","9e93bb","d3c5f8","ded7eb","fdf7ff"],
    ["5c97c2","001c2d","00496c","072233","689ec7","9ad2ff","c8ddf0","f7f9ff"],
    ["7e5893","251131","59356e","291932","b18ac5","e9bcff","e8d3ef","fff7fc"],
    ["ac84b5","25122b","593863","291a2d","b28bba","edbbf7","ead3eb","fff7fb"],
    ["d8b4de","302034","6a4d71","281b2b","ae8eb4","e8beef","e7d4e7","fff7fb"],
    ["5181af","001b30","094772","0c2133","719cc9","a4d0ff","cadcf1","f7f9ff"],
    ["80cee9","002a35","005f75","00232d","59a2ba","7bd8f8","c3dfea","f5fafd"],
    ["f3474e","390508","812024","3d1011","eb7573","ffbbb8","ffcfcc","fff8f7"],
    ["e0bb98","34220e","72502c","2b1d0d","b99169","f6c28f","efd6bf","fff8f4"],
    ["a7d1f8","0e283b","305b7c","0f212f","769dbf","a0d1fe","ccdced","f7f9ff"],
    ["a4daf6","062937","235d75","0b222c","6e9fb8","95d5f4","c9dde9","f6fafe"],
    ["b2dafd","102838","335b79","11212e","789dbb","a2d1f9","cddceb","f7f9ff"],
    ["eacc6d","2f2500","6a5500","281f00","b09643","eac95e","e9d9ae","fff8f0"],
    ["ebcb75","302400","6b5406","281e02","b1964a","ecc867","ebd8af","fff8f1"],
    ["a1a0be","18182a","414162","1e1e2d","9695b9","c9c8f6","dbd8ea","fcf8ff"],
    ["7a7f95","14192a","3a4362","1b1f2d","8f97b9","c0cbf6","d7d9ea","faf8ff"],
    ["ff9150","431900","913f00","391500","e27e43","ffbe9b","fed1ba","fff8f6"],
    ["f99271","441809","8f3f25","38150a","dd8061","ffbda8","ffd0c1","fff8f6"],
    ["fda071","411b05","8a441c","361707","d7845a","ffbd9e","ffd0bb","fff8f6"],
    ["ad646f","300e15","6e313c","33171c","cf848e","ffbac2","fccfd3","fff8f7"],
    ["58545a","1e1628","4c3e5f","231d2b","a292b5","d9c3f1","e1d6e8","fff7ff"],
    ["c98f5a","2b1400","653a0c","2f1b07","c48d5b","ffbf87","f7d3b7","fff8f5"],
    ["e7939e","3f1a20","86424d","34171b","d0838d","ffbac2","fdced3","fff8f7"],
    ["eda5bb","3b1c27","7f4659","311820","c7869a","ffb9ce","f7d0da","fff8f8"],
    ["dc7d96","330a18","752a42","37141e","d87e95","ffb9c9","fccfd7","fff8f7"],
    ["39110e","2d120f","683631","311917","c78982","ffbbb4","f8d1cd","fff8f7"],
    ["375b9d","01183d","1a4383","101f3b","7998da","b6ccff","d1daf4","f9f9ff"],
    ["2655ae","001741","003f97","0b1e43","7196ed","b9cbff","d2d9f4","faf8ff"],
    ["3b5d9b","02183b","1e4380","111f39","7a98d6","b5ccff","d1daf4","f9f9ff"],
    ["a89a93","291407","613b23","2d1b10","be8e71","fdbf99","f3d4c4","fff8f5"],
    ["3d3232","2a1314","63383a","2e1a1b","c08b8c","ffbbbc","f3d2d2","fff8f7"],
    ["425670","0e1a29","304660","17202c","869ab7","b4cef3","d3dae9","f8f9ff"],
    ["362d22","251703","5a3f18","2a1d0c","b59367","f1c58c","edd7be","fff8f4"],
    ["cb8964","2d1203","693719","311a0c","c98a67","ffbe9b","fad2be","fff8f6"],
    ["4f231d","2c120e","683730","301916","c68980","ffbcb2","f7d1cc","fff8f7"],
    ["794234","2d110a","6a3629","311913","ca8878","ffbcac","fad1c7","fff8f6"],
    ["623229","2c120d","68372e","301915","c7897e","ffbcaf","f8d1ca","fff8f6"],
    ["dfa3bc","381d2a","79485e","2e1923","bf89a0","feb8d6","f2d2dd","fff8f8"],
    ["de859b","320c18","722d41","35151e","d48095","ffb9c8","fccfd7","fff8f7"],
    ["87443b","300f0b","70322a","341713","d28479","ffbcb2","ffcfc8","fff8f7"],
    ["c26a54","330d05","752e1d","37160e","da816b","ffbcac","ffcfc4","fff8f6"],
    ["8c57b7","280940","5e2a88","2b153d","b783e0","e4beff","e6d3f0","fff7fd"],
    ["5c5a61","19172a","444162","1f1e2c","9995b8","cdc7f5","dcd8ea","fcf8ff"],
    ["3c3d5c","17182a","414262","1e1e2d","9596b9","c8c8f6","dad8ea","fcf8ff"],
    ["9a96c7","18172f","423f6b","1f1d30","9894c2","cbc6ff","dbd7ee","fcf8ff"],
    ["585b7b","16182a","3f4262","1d1f2d","9496b9","c6c9f6","d9d8ea","fbf8ff"],
    ["8d7c60","231803","564117","281e0b","b09565","eac78a","ead8bd","fff8f3"],
    ["e34b4d","390507","812023","3d1010","eb7572","ffbbb7","ffcfcc","fff8f7"],
    ["bcb4c3","292236","5e5173","221d2c","a092b6","d6c4f2","e0d6e9","fef7ff"],
    ["c6c1ce","272336","595375","201e2c","9b94b8","cfc6f4","ddd7e9","fdf8ff"],
    ["cac4d3","272336","5a5275","211e2c","9c94b7","d1c6f4","ded7e9","fdf7ff"]
  ],
  "P2":{
    "scene":[0,0,465,389],"portrait":[16,0,441,402],"name":[21,10,266,49,32],
    "level":[22,317,206,43,29],"kind":[22,358,300,25,16],
    "medal":[377,27,49,49],"tuning":[384,85,35,35],"tuneGap":43,
    "skills":[18,62,48,48],"abilityGap":61,"identity":[20,53,320,25,15],
    "arm":[459,7,390,88],"metrics":[464,101,369,272],"radar":[858,8,326,236],
    "record":[854,244,330,133],"badge":[889,248,255,34,18,1],
    "deck":[16,391,1168,152],"effects":[18,548,1164,40],"footer":[18,589,1164,26,13,1]
  },
  "P4":{
    "scene":[0,0,423,572],"portrait":[-23,46,471,496],"name":[20,12,305,61,37],
    "level":[21,489,186,44,31],"kind":[22,528,299,34,18],
    "medal":[345,34,52,52],"tuning":[353,100,38,38],"tuneGap":54,
    "skills":[17,103,55,55],"abilityGap":78,"identity":[19,67,310,30,17],
    "arm":[423,12,515,90],"metrics":[429,111,503,264],"radar":[410,376,261,188],
    "record":[663,384,280,174],"badge":[679,389,250,40,18,1],
    "deck":[16,577,928,247],"effects":[20,831,920,82],"footer":[20,917,920,35,14,1]
  },
  "B2":{
    "page":[1200,620],"ink":"edf8ff","faint":"b5d2e1","accent":"92e8f1",
    "top":"0b2235","end":"215370","pane":"102739","edge":"609eb7",
    "splash":[0,0,546,474],"veil":[267,0,379,470],
    "brand":[33,19,378,33,20],"title":[31,48,416,62,39],
    "sub":[33,112,396,42,19],"caption":[33,382,395,44,27],
    "score":[508,31,347,66,43],"scoreLabel":[510,9,338,28,17],
    "fields":[508,110,344,302],"row":46,"size":20,
    "radar":[873,16,304,245],"rankTag":[863,262,321,30,18,1],
    "place":[859,295,329,62,41,1],"tied":[859,355,329,36,20,1],
    "poster":[890,46,267,64,28,1],"percent":[873,108,304,90,56,1],
    "ratio":[879,199,292,36,20,1],"strip":[27,438,1146,127],
    "footer":[29,571,1142,38,17,1]
  },
  "B4":{
    "page":[960,960],"ink":"fff6ec","faint":"e3c8b9","accent":"ffdb8e",
    "top":"290f16","end":"773021","pane":"361a1b","edge":"b8864a",
    "splash":[0,78,540,580],"veil":[227,0,401,660],
    "brand":[28,19,431,36,22],"title":[27,52,457,65,41],
    "sub":[29,117,395,48,20],"caption":[29,568,402,49,31],
    "score":[473,49,454,72,54,2],"scoreLabel":[475,15,450,38,22,2],
    "fields":[470,139,452,253],"row":41,"size":22,
    "radar":[441,409,250,204],"rankTag":[679,428,250,40,21,1],
    "place":[673,469,264,82,40,1],"tied":[664,549,274,47,21,1],
    "poster":[445,410,238,56,24,1],"percent":[442,462,248,76,42,1],
    "ratio":[445,541,238,49,20,1],"strip":[24,644,912,208],
    "footer":[27,865,906,74,19,1]
  },
  "B1":{
    "width":1200,"top":"1b1a1a","end":"232325","ink":"f3f1ed","faint":"cfcacc","accent":"f4d79d",
    "pane":"2c2a2a","edge":"9a896e","columns":3,"topInset":96,"bottomInset":66,
    "brand":[31,18,625,56,28],"pageLabel":[652,19,514,54,20,2],
    "tile":[30,0,370,222],"step":[385,236],"splash":[116,1,254,221],
    "chip":[245,15,111,29],"badgeText":[248,15,105,29,15,1],
    "title":[16,12,222,40,22],"sub":[16,51,219,45,16],"score":[14,100,213,52,34],
    "place":[15,165,248,42,23],"badge":[306,160,53,53]
  },
  "B3":{
    "width":760,"top":"47312a","end":"241817","ink":"fff6ea","faint":"dfccbf","accent":"ffda88",
    "pane":"201619","edge":"916a42","topInset":304,"bottomInset":70,"step":258,
    "brand":[27,17,704,36,21],"title":[25,58,557,65,43],"score":[28,126,382,60,41],
    "place":[405,126,326,60,32,2],"sub":[28,189,704,38,20],
    "note":[27,248,704,36,19],"tile":[20,0,720,241],
    "pool":[18,10,425,56,24],"status":[445,10,255,56,20,2],
    "values":[18,68,680,43,23],"result":[345,130,343,53,29,2],"resultName":[349,183,339,39,18,2],"prize":[18,118,90,108],"gap":9
  },
  "accents":["ffce72","78d4e9","cab5ff","85d8c0","e5ad87"],
  "rings":[0.25,0.5,0.75,1]
})layout";
}
