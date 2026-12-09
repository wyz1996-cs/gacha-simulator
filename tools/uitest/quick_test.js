const http = require('http');

function req(method, path, body) {
  return new Promise((resolve, reject) => {
    const options = { hostname: '127.0.0.1', port: 42300, path: path, method: method };
    const req = http.request(options, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => resolve({ status: res.statusCode, body: data }));
    });
    req.on('error', reject);
    if (body) req.write(JSON.stringify(body));
    req.end();
  });
}

async function main() {
  console.log("=== Quick Test ===\n");
  
  // Reset campaign
  const cfg = JSON.stringify({
    prob: { base6: 0.008, base5: 0.08, pity10: 10, softStart: 65, softStep: 0.05, hardPity: 80, limitedChance: 0.5, limitedPity: 120, limMode: "SINCE_POOL_START" },
    freeTenAt: 30, nextBonusAt: 60, freeSem: "RESET_ONLY",
    pools: [{ id: "p0", name: "池 0", limitedChar: "char_0", nonLimited: ["std_6_0"] }]
  });
  
  await req('POST', '/api/campaign', cfg);
  const camData = await req('POST', '/api/campaign', '{}');
  console.log("Campaign response (raw):", camData.body.substring(0, 200));
  const camRes = JSON.parse(camData.body);
  console.log("Parsed:", JSON.stringify(camRes, null, 2));
}

main();
