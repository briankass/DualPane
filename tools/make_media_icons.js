// Draws the icons Windows shows for songs and videos that open with DualPane.
// Needs Playwright with Chromium: node tools/make_media_icons.js src
const {chromium}=require('playwright');const fs=require('fs');
const grad=(a,b)=>`<defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="${a}"/><stop offset="1" stop-color="${b}"/></linearGradient></defs>`;
const tile=(s,a,b)=>{const m=s<=24?64/s:3;return grad(a,b)+`<rect x="${m}" y="${m}" width="${64-2*m}" height="${64-2*m}" rx="${s<=24?11:13}" fill="url(#g)"/>`};
const song=s=>{const w=s<=20?6.5:s<=32?5.6:5;return tile(s,'#ff8a6b','#e8457a')+`<path d="M25 46V17.5l22-5V40" fill="none" stroke="#fff" stroke-width="${w}" stroke-linejoin="round" stroke-linecap="round"/><ellipse cx="${25+w/2-7.8}" cy="46" rx="7.8" ry="6.6" fill="#fff"/><ellipse cx="${47+w/2-7.8}" cy="40.5" rx="7.8" ry="6.6" fill="#fff"/>`};
const video=s=>{const small=s<=24;const ys=small?[16,32,48]:[14.5,26.2,37.8,49.5];const h=small?7:6;
 const holes=ys.map(y=>`<rect x="8.5" y="${y-h/2}" width="${h}" height="${h}" rx="1.5" fill="#fff" fill-opacity=".78"/><rect x="${55.5-h}" y="${y-h/2}" width="${h}" height="${h}" rx="1.5" fill="#fff" fill-opacity=".78"/>`).join('');
 return tile(s,'#8f7bff','#5b3fd6')+holes+`<path transform="translate(-2.2 0)" d="M26 21.5v21a1.8 1.8 0 0 0 2.7 1.5l17-10.4a1.8 1.8 0 0 0 0-3.1l-17-10.5A1.8 1.8 0 0 0 26 21.5z" fill="#fff"/>`};
(async()=>{const b=await chromium.launch();const p=await b.newPage({viewport:{width:300,height:300}});
for(const [name,f] of [['song',song],['video',video]]){const im=[];for(const s of [16,20,24,32,40,48,64,256]){await p.setContent(`<style>body{margin:0;background:transparent}svg{display:block}</style><svg width="${s}" height="${s}" viewBox="0 0 64 64">${f(s)}</svg>`);const d=await p.screenshot({omitBackground:true,clip:{x:0,y:0,width:s,height:s}});im.push([s,d]);}
const h=Buffer.alloc(6+16*im.length);h.writeUInt16LE(1,2);h.writeUInt16LE(im.length,4);let o=h.length;im.forEach(([s,d],i)=>{const e=6+16*i;h[e]=s&255;h[e+1]=s&255;h.writeUInt16LE(1,e+4);h.writeUInt16LE(32,e+6);h.writeUInt32LE(d.length,e+8);h.writeUInt32LE(o,e+12);o+=d.length});
fs.writeFileSync(`${process.argv[2]}/${name}.ico`,Buffer.concat([h,...im.map(x=>x[1])]))}await b.close()})();
