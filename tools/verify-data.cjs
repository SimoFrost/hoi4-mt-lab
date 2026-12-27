const fs=require("node:fs"), path=require("node:path"), assert=require("node:assert/strict");
const data=path.resolve(__dirname,"../data");
function csv(file){
 const [head,...rows]=fs.readFileSync(path.join(data,file),"utf8").trim().split(/\r?\n/).map(line=>line.split(",").map(x=>x.replace(/^"|"$/g,"")));
 return rows.map(r=>{assert.equal(r.length,head.length);return Object.fromEntries(head.map((h,i)=>[h,r[i]]))});
}
const trial=csv("trial-240d/trial.csv");
assert.deepEqual(trial.map(x=>Number(x.Budget)),[60,100,100,60,100,60,60,100]);
const speed=b=>{
 const v=trial.filter(x=>+x.Budget===b).map(x=>+x.MsDay).sort((a,b)=>a-b);
 return 2000/(v[1]+v[2]);
};
console.log("60ms",speed(60).toFixed(4),"100ms",speed(100).toFixed(4),"delta %",((speed(100)/speed(60)-1)*100).toFixed(2));
const proc=csv("trial-240d/stable/process.csv");
const a=proc[0], b=proc.at(-1);
console.log("Game CPU (12 logical processors) %",((b.game_ms-a.game_ms)*100/(b.elapsed_ms-a.elapsed_ms)/12).toFixed(2));
for(const [folder,name,n] of [["trial-240d","supply-stages",48],["trial-666d","stages",133]]){
 const groups=new Map();
 for(const row of csv(folder+"/"+name+".csv")){
  assert.equal(+row.Calls,120);
  if(!groups.has(row.Hour))groups.set(row.Hour,[]);
  groups.get(row.Hour).push(row);
 }
 assert.equal(groups.size,n);
 let pair=0,total=0;
 for(const rows of groups.values()){
  assert.equal(rows.length,21);
  assert.equal(new Set(rows.map(r=>r.Site)).size,21);
  rows.sort((a,b)=>b.Wall-a.Wall);
  assert.deepEqual(rows.slice(0,2).map(r=>r.Site),["0x00f50bce","0x00f503ea"]);
  pair+=Number(rows[0].Wall)+Number(rows[1].Wall);
  total+=rows.reduce((s,r)=>s+Number(r.Wall),0);
 }
 console.log(folder,"windows",groups.size,"top two supply share %",(100*pair/total).toFixed(2));
}
const final=fs.readFileSync(path.join(data,"trial-666d/session.log"),"utf8");
assert.match(final,/METRICS:FINAL.*Daily\(n=666\)/);
assert.match(final,/selected=100 .*saved=true/);
console.log("Dataset verification passed");
