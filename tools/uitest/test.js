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
  console.log("Testing /api/ping:", (await req('GET', '/api/ping')).body);
}
main();
