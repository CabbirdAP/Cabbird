// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Offline copies of the same two MIT layouts as the website. No CDN,
// fonts, remote images, account keys or scripting in the exported page.
namespace skd_export::portable {
inline constexpr char Credits[]=R"credits(<!--
Gumakulka/genshin-build-card @849a65ef54
src/js/ui/export-card.js, src/css/showcase.css, src/css/polish.css
MIT License

Copyright (c) 2026 Gumakulka

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

YSER14/astrbot_plugin_miao @9617c739ea
worker/templates/wish-report.html
MIT License

Copyright (c) 2026 sombe

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
-->)credits";

inline constexpr char Gallery[]=R"css(
body{margin:0;background:#0c0a07;color:#fff;font:16px/1.5 "Microsoft YaHei UI",sans-serif}
main{max-width:1080px;margin:0 auto;padding:16px}
.sc { position: relative; display: grid; grid-template-columns: minmax(0, .95fr) minmax(0, 1fr) minmax(0, 1.2fr); min-height: 470px; margin-top: 16px; overflow: hidden; color: #fff; background: radial-gradient(120% 90% at 0% 0%, color-mix(in srgb, var(--accent) 36%, #15110b), #0c0a07 72%); border: 1px solid color-mix(in srgb, var(--accent) 50%, var(--border)); border-radius: 16px; box-shadow: 0 16px 50px rgba(0, 0, 0, 0.35), 0 0 40px color-mix(in srgb, var(--accent) 18%, transparent);}
.sc::after { content: ''; position: absolute; inset: 0; z-index: 1; pointer-events: none; background: linear-gradient(90deg, rgba(0, 0, 0, 0.1), rgba(0, 0, 0, 0.45) 55%, rgba(0, 0, 0, 0.55));}
.sc > * { position: relative; z-index: 2;}
.sc-bg { position: absolute; inset: 0; z-index: 0; opacity: 0.4;}
.sc > .sc-bg { position: absolute; z-index: 0;}
.sc-bg-img { display: block; width: 100%; height: 100%; object-fit: cover;}
.sc-left { display: flex; flex-direction: column; justify-content: space-between; min-height: 470px; padding: 18px;}
.sc-splash { position: absolute; inset: 0; z-index: 0; -webkit-mask-image: linear-gradient(90deg, #000 62%, transparent); mask-image: linear-gradient(90deg, #000 62%, transparent);}
.sc-splash-img { display: block; width: 100%; height: 100%; object-fit: cover; object-position: 42% 18%;}
.sc-left > *:not(.sc-splash) { position: relative; z-index: 1;}
.sc-name { margin: 0; font-family: var(--font-display); font-size: 1.6rem; letter-spacing: 0.04em; text-shadow: 0 2px 12px rgba(0, 0, 0, 0.8);}
.sc-title { min-height: 1em; font-size: 12px; color: var(--accent); letter-spacing: 0.08em; text-transform: uppercase;}
.sc-level { margin-top: 4px; font-size: 15px; font-weight: 700; text-shadow: 0 2px 8px rgba(0, 0, 0, 0.8);}
.sc-bottom { display: flex; align-items: flex-end; justify-content: space-between; gap: 10px;}
.sc-const, .sc-talent { position: relative; display: grid; place-items: center; width: 38px; height: 38px; background: rgba(0, 0, 0, 0.55); border: 2px solid var(--accent); border-radius: 50%; backdrop-filter: blur(4px);}
.sc-const img, .sc-talent img { width: 100%; height: 100%; padding: 3px; object-fit: contain; border-radius: 50%;}
.sc-player { font-size: 12px; color: rgba(255, 255, 255, 0.75); text-shadow: 0 1px 6px rgba(0, 0, 0, 0.8);}
.sc-mid { display: flex; flex-direction: column; gap: 14px; padding: 18px 14px;}
.sc-weapon { display: flex; align-items: center; gap: 12px;}
.sc-weapon-icon { width: 72px; height: 72px; object-fit: contain; filter: drop-shadow(0 4px 10px rgba(0, 0, 0, 0.6));}
.sc-weapon-name { margin-bottom: 6px; font-family: var(--font-display); font-size: 1.05rem;}
.sc-chips { display: flex; flex-wrap: wrap; gap: 6px;}
.sc-chip { padding: 3px 9px; font-size: 12px; font-weight: 600; background: rgba(255, 255, 255, 0.12); border-radius: 8px;}
.sc-chip.gold { color: #15110b; background: var(--accent);}
.sc-stat { display: flex; align-items: baseline; justify-content: space-between; padding: 7px 0; font-size: 14px; border-bottom: 1px solid rgba(255, 255, 255, 0.12);}
.sc-stat-name { color: rgba(255, 255, 255, 0.78);}
.sc-stat-value { display: flex; flex-direction: column; align-items: flex-end; font-size: 15px; font-weight: 700; font-variant-numeric: tabular-nums;}
.sc-base { font-size: 10px; font-weight: 500; color: rgba(255, 255, 255, 0.6);}
.sc-arts { display: grid; gap: 8px; padding: 12px;}
.sc-art { display: grid; grid-template-columns: 86px 1fr; gap: 10px; padding: 8px 10px; background: rgba(0, 0, 0, 0.38); border: 1px solid rgba(255, 255, 255, 0.1); border-radius: 12px;}
.sc-art-left { display: flex; flex-direction: column; align-items: center; text-align: center;}
.sc-art-icon { position: relative; width: 56px; height: 56px;}
.sc-art-img { width: 100%; height: 100%; object-fit: contain;}
.sc-art-level { position: absolute; right: -6px; bottom: -2px; padding: 0 5px; font-size: 11px; font-weight: 700; background: rgba(0, 0, 0, 0.75); border-radius: 6px;}
.sc-main-value { margin-top: 4px; font-size: 17px; font-weight: 800; line-height: 1.1;}
.sc-main-label { font-size: 10px; color: rgba(255, 255, 255, 0.65); letter-spacing: 0.06em;}
.sc-stars { font-size: 10px; color: #ffcc4d; letter-spacing: 1px;}
.sc { --accent: #e8c872; --font-display: inherit; --border: #ffffff36; --spacing: 0.25rem; width:100%; margin-bottom:18px; font-size:14px; line-height:1.5; overflow-wrap:anywhere; color-scheme:dark;}
.sc :is(.sc-stat,.sc-sub,.sc-player,.sc-subs,.sc-mid,.sc-arts,.sc-left,.sc-art){min-width:0}
.sc .sc-stat{gap:10px}
.sc .sc-stat:has(.sc-const),.sc .sc-stat-name.sc-chips{align-items:center}
.sc .sc-stat-name{flex-shrink:0;max-width:60%}
.sc .sc-stat-value{text-align:end}
.sc :is(.sc-name,.sc-weapon-name){color:white;line-height:1.3;margin:0;font-weight:700}
.sc .sc-bg img,.sc .sc-splash img{width:100%;height:100%;margin:0;max-height:none;border-radius:0}
.sc .sc-splash-img{object-fit:contain;object-position:center 56%}
[data-build-card]{container:loadout / inline-size}
.sc.sc-build{margin:0;grid-template-columns:minmax(0,1.05fr) minmax(0,1fr) minmax(0,1fr)}
.sc.sc-build a{color:inherit;font-weight:inherit}
.sc.sc-build .sc-head,.sc.sc-build .sc-bottom{position:relative;z-index:1}
.sc.sc-build .sc-splash{top:38px;bottom:50px}
.sc.sc-build .sc-splash-img{object-position:center}
.sc.sc-build .sc-weapon img{width:62px;height:62px;margin:0;flex-shrink:0}
.sc.sc-build .sc-art{grid-template-columns:56px minmax(0,1fr);align-items:center}
.sc.sc-build .sc-art-img{margin:0;object-fit:contain}
.sc.sc-build .sc-art-level{white-space:nowrap}
.sc.sc-build .sc-art:has(.sc-art-img) .sc-chip:nth-child(2){display:none}
.sc.sc-build .sc-main-label{font-size:12px}
.sc.sc-build .sc-main-value{margin:4px 0;font-size:15px;line-height:1.4}
.sc.sc-build .sc-arts{align-content:center;min-width:0}
.sc.sc-build .sc-weapon-name{overflow-wrap:anywhere}
.sc.sc-build :is(.sc-stats,dd){margin:0}
.sc.sc-build .sc-stat-name{max-width:55%}
.sc.sc-build .sc-bg-img{scale:1.25}
.sc.sc-build .sc-left{min-height:430px}
@container loadout (width < 900px){ .sc.sc-build{grid-template-columns:repeat(2,minmax(0,1fr))}
.sc.sc-build .sc-arts{grid-column:1/-1;grid-template-columns:repeat(auto-fit,minmax(min(100%,174px),1fr))}
.sc.sc-build .sc-left{min-height:336px}
}
@container loadout (width < 530px){ .sc.sc-build{grid-template-columns:minmax(0,1fr)}
.sc.sc-build .sc-left{min-height:298px;padding:12px}
.sc.sc-build .sc-splash{top:40px;bottom:18px}
.sc.sc-build .sc-stat{flex-wrap:wrap;gap:4px}
.sc.sc-build .sc-mid{padding:10px}
.sc.sc-build .sc-name{font-size:1.3rem}
.sc.sc-build .sc-weapon{gap:6px;flex-wrap:wrap}
.sc.sc-build .sc-weapon img{width:48px;height:48px}
}
.sc.sc-build .sc-bottom .sc-chips{width:100%}
.sc.sc-build .sc-left{padding-bottom:26px}
.sc.sc-build .sc-subs{grid-template-columns:minmax(0,1fr);gap:3px}
.sc.sc-build .sc-main-value{margin-block:1px;line-height:1.3}
.sc.sc-build .sc-art{gap:12px}
.sc.sc-build .sc-stats{display:grid;gap:3px}
.sc.sc-build .sc-chip{white-space:nowrap}
.sc.sc-build .sc-subs .sc-chips{width:100%}
.sc.sc-build .sc-weapon{align-items:center}
.sc.sc-build .sc-weapon>div{flex-grow:1}
.sc.sc-build .sc-weapon .sc-chips{width:100%}
.sc.sc-build .sc-splash{bottom:66px}
)css";

inline constexpr char Report[]=R"css(
body{margin:0;background:#f0edf2;color:#221d31;font:16px/1.5 "Microsoft YaHei UI",sans-serif}
main{max-width:840px;margin:0 auto}
.miao-report { width:100%; padding: 18px; color: #221d31; background: #f0edf2; font-size:16px }
.miao-report header { padding: 22px 24px; color: #fcf5ec; background: linear-gradient(115deg,#211831,#3a2f50); border-radius: 18px }
.miao-report .heading, .miao-report .pool-heading { display: flex; align-items: center; justify-content: space-between; gap: 18px }
.miao-report .miao-title, .miao-report .miao-subtitle, .miao-report p { margin: 0 }
.miao-report .miao-title { font-size: 36px; letter-spacing: .05em }
.miao-report .account { color: #e2c998; margin-top: 5px }
.miao-report .scope { text-align: right; line-height: 1.7; color: #e2c998 }
.miao-report .metrics { display: grid; grid-template-columns: repeat(auto-fit,minmax(min(120px,100%),1fr)); gap: 15px 10px }
.miao-report header .metrics { grid-template-columns: repeat(3,minmax(0,1fr)); margin: 23px 0 18px; padding-top: 16px; border-top: 1px solid #ffffff35 }
.miao-report .metric b { display: block; font-size: 26px; font-variant-numeric: tabular-nums; line-height: 1.15 }
.miao-report .metric span { display: block; font-size: 13px; opacity: .82; margin-top: 3px }
.miao-report .notes { color: #e7d9ec; font-size: 13px; line-height: 1.7 }
.miao-report .pool-main { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; align-items: start; margin-top: 18px }
.miao-report .pool-main.single { grid-template-columns: minmax(0, 1fr) }
.miao-report .column { display: grid; gap: 16px }
.miao-report .column:empty { display: none }
.miao-report section { background: #fffdf9; padding: 18px; border: 1px solid #ded5e3; border-radius: 14px }
.miao-report .pool-heading { padding-bottom: 12px; margin-bottom: 15px; border-bottom: 2px solid #e7dfec }
.miao-report .miao-subtitle { font-size: 22px }
.miao-report .pool-heading b { color: #654c78; font-size: 22px }
.miao-report{container:printout / inline-size;max-width:840px;margin-inline:auto;border-radius:18px}
.miao-report header{position:relative;overflow:hidden}
.miao-report header>*:not(img){position:relative}
.miao-report header>.sc-bg-img{position:absolute;inset:0;height:100%;width:100%;object-fit:cover;opacity:.23;border-radius:0;margin:0}
.miao-report .miao-title{color:inherit;font-size:28px;line-height:1.36}
.miao-report .miao-subtitle{color:inherit;font-size:19px;line-height:1.4}
.miao-report .sc-weapon{width:110px;flex-shrink:0}
.miao-report .sc-weapon-icon{width:100%;height:auto;max-height:140px;margin:0}
.miao-report .pool-main{line-height:1.55;gap:12px}
.miao-report .pool-main>p{color:inherit;margin:0;line-height:1.65}
.miao-report .metric{min-width:0;overflow-wrap:anywhere}
.miao-report .metric b{font-size:24px}
.miao-report .du-list{display:grid;gap:8px;color:inherit}
.miao-report .du-list-row{display:flex;flex-wrap:wrap;gap:6px 14px;justify-content:space-between;padding:6px 0}
.miao-report .du-list-row>strong{color:inherit}
.miao-report .award-grid figure{margin:0}
.miao-report .award-grid figcaption{margin:0;white-space:normal}
.miao-report .award-grid .portrait img{margin:0}
.miao-report .du-divider{color:#654c78}
@container printout (width < 380px) {
  .miao-report header,.miao-report section{padding:14px}
  .miao-report .miao-title{font-size:21px}
  .miao-report .heading{gap:6px;flex-wrap:wrap}
  .miao-report .heading>div:first-child{flex:1 1 100px}
  .miao-report .heading .sc-weapon{width:64px}
  .miao-report .metric b{font-size:20px}
}
)css";
} // namespace skd_export::portable
