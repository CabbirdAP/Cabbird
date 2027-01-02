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
namespace skd_export {
inline constexpr char ScoreTemplates[] = R"layout({
  "scale":2,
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
