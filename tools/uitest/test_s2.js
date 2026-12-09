const http = require('http');

function req(method, path, body) {
  return new Promise((resolve, reject) => {
    const options = { hostname: '127.0.0.1', port: 45894, path: path, method: method };
    if (body) {
      options.headers = {
        'Content-Type': 'application/json',
        'Content-Length': Buffer.byteLength(body)
      };
    }
    const req = http.request(options, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => resolve({ status: res.statusCode, body: JSON.parse(data) }));
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

async function main() {
  console.log("=== Debug S-2 ===\n");
  
  const CONFIG = '{"prob":{"base6":0.008,"base5":0.08,"pity10":10,"softStart":65,"softStep":0.05,"hardPity":80,"limitedChance":0.5,"limitedPity":120,"limMode":"SINCE_POOL_START"},"freeTenAt":30,"nextBonusAt":60,"freeSem":"RESET_ONLY","pools":[{"id":"p0","name":"池 0","limitedChar":"char_0","nonLimited":["std_6_0"]}]}';
  
  await req('POST', '/api/campaign', CONFIG);
  console.log("Campaign set");
  
  for (let i = 0; i < 3; i++) {
    const res = await req('POST', '/api/pull', '{"count":10}');
    console.log(`Pull ${i+1}: poolPulls=${res.body.state.counters.poolPulls}, freeTenGranted=${res.body.state.flags.freeTenGranted}`);
  }
  
  const state = await req('GET', '/api/state');
  console.log("State before free ten:", JSON.stringify(state.body));
  
  const ftRes = await req('POST', '/api/free-ten');
  console.log("Free ten response:");
  console.log("  status:", ftRes.status);
  console.log("  body:", JSON.stringify(ftRes.body, null, 2));
}

main();
