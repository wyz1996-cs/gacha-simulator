const http = require('http');

function req(method, path) {
  return new Promise((resolve, reject) => {
    const options = { hostname: '127.0.0.1', port: 42300, path: path, method: method };
    const req = http.request(options, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => resolve({ status: res.statusCode, body: data }));
    });
    req.on('error', reject);
    req.end();
  });
}

async function main() {
  console.log("=== All Routes Test ===\n");
  
  const routes = [
    '/api/ping',
    '/api/state',
    '/api/campaign',
    'GET /api/ping HTTP/1.1\r\nHost: localhost\r\n\r\n',
  ];
  
  for (const r of routes) {
    console.log(`\n--- ${r} ---`);
    const res = await req('GET', r);
    console.log("Status:", res.status, "Body:", res.body.substring(0, 100));
  }
}

main();
