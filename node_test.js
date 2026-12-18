// node_test.js —— 用 process.dlopen 载入 xpkgsort.so，调用导出的 sort()
//
//   node  node_test.js <path-to-xpkgsort.so>
//   bun   node_test.js <path-to-xpkgsort.so>
//   deno  run --allow-ffi node_test.js <path-to-xpkgsort.so>
//
// node 的 require() 只认 .node 扩展名 → 这里用 process.dlopen 直接指定 .so 路径。
const path = process.argv[2];
const m = { exports: {} };
process.dlopen(m, path);
console.log(JSON.stringify(m.exports.sort("pear\napple\nbanana")));
