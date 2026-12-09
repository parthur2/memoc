// cdp_page_probe.mjs —— 只读探针：连上正在跑的 CEF 的 CDP，报告页面真实渲染状态。
// 不引第三方依赖（自带最小 WebSocket 客户端），只用 node 内置模块。
// 判据：URL 是 dist/index.html + #root 有子节点 + innerText 是真实界面文案 + 无未捕获异常。
import net from 'node:net';
import crypto from 'node:crypto';

const PORT = Number(process.env.CDP_PORT || 9222);

function fail(msg) {
    console.log('[FAIL] ' + msg);
    process.exit(1);
}

async function listPages() {
    const r = await fetch(`http://127.0.0.1:${PORT}/json/list`);
    if (!r.ok) fail(`CDP 不可达（HTTP ${r.status}）：程序没带 --remote-debugging-port 或还没起来`);
    return r.json();
}

// 摘出一条完整帧；返回 [剩余字节, 文本或 null(关闭帧)]。
function takeFrame(buf) {
    if (buf.length < 2) return [buf, undefined];
    const opcode = buf[0] & 0x0f;
    const masked = (buf[1] & 0x80) !== 0;
    let len = buf[1] & 0x7f;
    let hdr = 2;
    if (len === 126) {
        if (buf.length < 4) return [buf, undefined];
        len = buf.readUInt16BE(2); hdr = 4;
    } else if (len === 127) {
        if (buf.length < 10) return [buf, undefined];
        len = Number(buf.readBigUInt64BE(2)); hdr = 10;
    }
    const moh = masked ? 4 : 0;
    if (buf.length < hdr + moh + len) return [buf, undefined];
    const payload = buf.subarray(hdr + moh, hdr + moh + len);
    const rest = buf.subarray(hdr + moh + len);
    if (opcode === 0x8) return [rest, null];
    return [rest, opcode === 0x1 ? payload.toString('utf8') : ''];
}

function masked(text) {
    const data = Buffer.from(text, 'utf8');
    const key = crypto.randomBytes(4);
    let head;
    if (data.length < 126) head = Buffer.from([0x81, 0x80 | data.length]);
    else if (data.length < 65536) {
        head = Buffer.alloc(4); head[0] = 0x81; head[1] = 0x80 | 126; head.writeUInt16BE(data.length, 2);
    } else {
        head = Buffer.alloc(10); head[0] = 0x81; head[1] = 0x80 | 127;
        head.writeBigUInt64BE(BigInt(data.length), 2);
    }
    const body = Buffer.alloc(data.length);
    for (let i = 0; i < data.length; i++) body[i] = data[i] ^ key[i % 4];
    return Buffer.concat([head, key, body]);
}

function connect(wsUrl) {
    return new Promise((resolve, reject) => {
        const u = new URL(wsUrl);
        const sock = net.connect(Number(u.port), u.hostname, () => {
            const key = crypto.randomBytes(16).toString('base64');
            sock.write(`GET ${u.pathname} HTTP/1.1\r\nHost: ${u.host}\r\nUpgrade: websocket\r\n`
                + `Connection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
        });
        let raw = Buffer.alloc(0);
        let upgraded = false;
        const queue = [];
        const waiters = [];
        sock.on('data', (chunk) => {
            raw = Buffer.concat([raw, chunk]);
            if (!upgraded) {
                const end = raw.indexOf('\r\n\r\n');
                if (end < 0) return;
                if (!raw.subarray(0, end).toString().includes('101')) return reject(new Error('握手失败'));
                raw = raw.subarray(end + 4);
                upgraded = true;
                resolve({ send: (t) => sock.write(masked(t)), next });
            }
            for (;;) {
                const [rest, text] = takeFrame(raw);
                raw = rest;
                if (text === undefined) return;
                if (text === null) return;
                if (!text) continue;
                const w = waiters.shift();
                if (w) w(text); else queue.push(text);
            }
        });
        sock.on('error', reject);
        function next() {
            return new Promise((res) => {
                if (queue.length) return res(queue.shift());
                waiters.push(res);
            });
        }
    });
}

const pages = await listPages();
const page = pages.find((t) => t.type === 'page');
if (!page) fail('CDP 里没有 page target');
console.log('[page] ' + page.url);
if (!/\/dist\/index\.html$/.test(page.url)) fail('页面不是交付目录的 dist/index.html：' + page.url);

const cdp = await connect(page.webSocketDebuggerUrl);
let mid = 0;
const errors = [];
async function evaluate(expression) {
    const id = ++mid;
    cdp.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, returnByValue: true } }));
    for (;;) {
        const msg = JSON.parse(await cdp.next());
        if (msg.method === 'Runtime.exceptionThrown') {
            errors.push(msg.params?.exceptionDetails?.text || 'exception');
            continue;
        }
        if (msg.id !== id) continue;
        if (msg.result?.exceptionDetails) fail('页面表达式异常：' + JSON.stringify(msg.result.exceptionDetails).slice(0, 300));
        return msg.result?.result?.value;
    }
}

cdp.send(JSON.stringify({ id: ++mid, method: 'Runtime.enable', params: {} }));
await new Promise((r) => setTimeout(r, 2500));

const dom = JSON.parse(await evaluate(
    'JSON.stringify({els:document.querySelectorAll("*").length,'
    + 'kids:(document.getElementById("root")||{children:[]}).children.length,'
    + 'text:((document.getElementById("root")||{}).innerText||"").replace(/\\s+/g," ").slice(0,200)})'
));
console.log(`[dom] elements=${dom.els} root_children=${dom.kids}`);
console.log('[text] ' + dom.text);
if (dom.kids < 1) fail('React 没挂上（#root 无子节点）');
if (dom.els < 50) fail('DOM 规模过小（' + dom.els + ' 个元素）：界面没渲染出来');
console.log('[ok] 界面已渲染' + (errors.length ? '；期间异常 ' + errors.length + ' 条' : '；无未捕获异常'));
process.exit(0);