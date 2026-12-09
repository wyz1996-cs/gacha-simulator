const http = require('http');

async function req(method, path, body) {
  return new Promise((resolve, reject) => {
    const options = { hostname: '127.0.0.1', port: 42300, path: path, method: method };
    if (body) {
      options.headers = {
        'Content-Type': 'application/json',
        'Content-Length': Buffer.byteLength(body)
      };
    }
    const req = http.request(options, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => resolve(JSON.parse(data)));
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

async function fetch(path) { return await req('GET', path); }
async function post(path, body) { return await req('POST', path, body); }

const CONFIG = '{"prob":{"base6":0.008,"base5":0.08,"pity10":10,"softStart":65,"softStep":0.05,"hardPity":80,"limitedChance":0.5,"limitedPity":120,"limMode":"SINCE_POOL_START"},"freeTenAt":30,"nextBonusAt":60,"freeSem":"RESET_ONLY","pools":[{"id":"p0","name":"池 0","limitedChar":"char_0","nonLimited":["std_6_0"]}]}';

async function testS1() {
  console.log("=== S-1: 常规十连 ===");
  await post('/api/campaign', CONFIG);
  let before = await fetch('/api/state');
  console.log("before:", JSON.stringify(before));
  await post('/api/pull', '{"count":10}');
  let after = await fetch('/api/state');
  console.log("after:", JSON.stringify(after));
  
  if (!after.counters || !after.counters.poolPulls) throw new Error("poolPulls 应为 10");
  console.log("✓ S-1 通过");
}

async function main() { try { await testS1(); console.log("\n✅ 通过！") } catch (err) { console.error("❌ 失败:", err.message); process.exitCode = 1; } }
main();
