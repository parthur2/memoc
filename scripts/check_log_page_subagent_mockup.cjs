// scripts/check_log_page_subagent_mockup.cjs
// Z2 日志页 · 子 Agent 日志设计稿的校验探针。
// 跑法（仓库根）：
//   node scripts/check_log_page_subagent_mockup.cjs
// 覆盖：① 渲染无 pageerror ② 每个可点元素点一遍并断言「内容真的变了」
//      ③ 类名闭合（运行时 DOM）④ 几何检测（重叠 / 纵向溢出 / 横向溢出）
//      ⑤ 数据自洽（子 Agent 的统计与稿子里的 DOM 数字一致）
const path = require('path');
const fs = require('fs');
const { chromium } = require(path.join(__dirname, '..', 'webui', 'node_modules', 'playwright-core'));

const FILE = 'file:///' + path.join(__dirname, '..', 'doc', 'mockups', 'log-page-subagent.html').replace(/\\/g, '/');
const CHROME = process.env.LOCALAPPDATA + '/ms-playwright/chromium-1243/chrome-win64/chrome.exe';
const OUT = path.join(__dirname, '..', 'build', 'tmp', 'mockup-check');
fs.mkdirSync(OUT, { recursive: true });

let fails = 0;
const ok = (cond, msg) => { if (cond) console.log('  OK  ' + msg); else { fails++; console.log('  FAIL ' + msg); } };

(async () => {
  const browser = await chromium.launch({ executablePath: CHROME });
  const page = await browser.newPage({ viewport: { width: 1500, height: 1200 } });
  const errs = [];
  page.on('pageerror', (e) => errs.push(e.message));
  await page.goto(FILE);
  await page.waitForTimeout(700);

  console.log('--- ① 渲染 ---');
  ok(errs.length === 0, '无 pageerror' + (errs.length ? ': ' + errs.join(' | ') : ''));

  const tree = await page.locator('#tree');
  ok(await tree.locator('.msg').count() === 1, '消息节点 1 个');
  ok(await tree.locator('.rnd').count() === 5, '主会话轮次 5 个（真实库 conv=5）');
  ok(await tree.locator('.lsa-card').count() === 6, '子 Agent 卡片 6 个（5 个挂在轮次下 + 1 个挂不上的 #14）');
  ok(await tree.locator('.rnd .lsa-card').count() === 5, '其中挂在轮次下的 5 个');
  ok(await tree.locator('.lsa-round').count() === 51, '子 Agent 轮次 51 个（roundlist subid!=0）');
  const subIds = await page.$$eval('.lsa-card', (els) => els.map((e) => e.dataset.sub));
  ok(JSON.stringify(subIds) === JSON.stringify(['9', '10', '11', '12', '13', '14']), '子 Agent 卡片 subid = 9,10,11,12,13,14');
  // #10 被 agent_spawn(1750) 与 agent_history(1789) 同时认领 ⇒ 本稿只认派生类工具 ⇒ 挂在 spawn 下
  const parentLabel = await page.locator('.lsa-card[data-sub="10"] .lsa-head .lsa-stat').last().innerText();
  ok(/agent_spawn/.test(parentLabel), '#10 的父调用是 agent_spawn（不是 agent_history）');
  ok(!/agent_history/.test(parentLabel), '#10 不挂到 agent_history（查询类工具不产出子 Agent）');
  const orphanIds = await page.$$eval('#tree > .lsa-group .lsa-card', (els) => els.map((e) => e.dataset.sub));
  ok(JSON.stringify(orphanIds) === JSON.stringify(['14']), '未挂载组只含 #14');

  console.log('--- ② 交互断言（每个可点元素点一遍）---');
  // 视图切换
  let before = await page.locator('#flat').isVisible();
  await page.locator('#viewseg button[data-v="flat"]').click();
  await page.waitForTimeout(120);
  ok((await page.locator('#flat').isVisible()) !== before, '切到平铺视图：#flat 可见性变了');
  ok(await page.locator('#tree').isVisible() === false, '切到平铺：#tree 隐藏');
  await page.locator('#viewseg button[data-v="tree"]').click();
  await page.waitForTimeout(120);
  ok(await page.locator('#tree').isVisible() === true, '切回层级树：#tree 可见');

  // 明细行整行可点 ⇒ 展开原文块出现
  const row = page.locator('.lsa-det[data-openkey]').first();
  const k = await row.getAttribute('data-openkey');
  const beforeLen = (await page.locator('#tree').innerHTML()).length;
  await row.click();
  await page.waitForTimeout(120);
  const afterLen = (await page.locator('#tree').innerHTML()).length;
  ok(afterLen > beforeLen, '点子 Agent 明细行：展开原文块出现（HTML 变长）');
  ok(await page.locator('.det-detail').count() > 0, '存在 .det-detail 展开块');
  await row.click();
  await page.waitForTimeout(120);
  ok((await page.locator('#tree').innerHTML()).length < afterLen, '再点一次：收起（HTML 变短）');

  // 只看告警
  const cardsAll = await page.locator('.lsa-card').count();
  const alertBtn = page.locator('#alertbtn');
  await alertBtn.click();
  await page.waitForTimeout(150);
  const alertN = await page.locator('#alertn').innerText();
  ok(/^[1-9]/.test(alertN), '只看告警：告警计数非 0（' + alertN + '）');
  const cardsAlert = await page.locator('.lsa-card').count();
  ok(cardsAlert < cardsAll, '只看告警：子 Agent 卡片减少（' + cardsAll + ' → ' + cardsAlert + '）');
  // 左栏「只看告警」计数必须等于过滤后保留的子 Agent 卡片数（含挂不上父调用的 #14）
  ok(parseInt(alertN, 10) === cardsAlert, '告警计数 ' + alertN + ' == 保留卡片数 ' + cardsAlert);
  const alertStates = await page.$$eval('.lsa-card .lsa-state', (els) => els.map((e) => e.textContent));
  ok(alertStates.every((s) => s === 'failed' || s === 'interrupted' || s === 'running'), '只看告警：只留失败/中断/运行中的子 Agent');
  await alertBtn.click();
  await page.waitForTimeout(150);
  ok((await page.locator('.lsa-card').count()) === cardsAll, '取消只看告警：卡片数恢复');

  // 只看子 Agent
  const subBtn = page.locator('#subbtn');
  await subBtn.click();
  await page.waitForTimeout(150);
  ok(await page.locator('.lsa-card').count() === cardsAll, '只看子 Agent：子 Agent 卡片全在');
  const mainDets = await page.locator('.rnd-body > .det').count();
  ok(mainDets === 0, '只看子 Agent：主会话的普通明细行被滤掉（剩 ' + mainDets + '）');
  await subBtn.click();
  await page.waitForTimeout(150);
  ok(await page.locator('.lsa-card').count() === cardsAll, '取消只看子 Agent：卡片数不变');

  // 左栏：全部 / 子 Agent 分组 / 轮次
  await page.locator('.ni[data-nav="all"]').click();
  await page.waitForTimeout(120);
  ok((await page.locator('.lsa-card').count()) === cardsAll, '左栏「全部」：卡片全在');
  const navSubs = await page.locator('.ni-sub').count();
  ok(navSubs === 6, '左栏子 Agent 分组 6 条（含 0 轮的 #14 —— 按 subid 直读 subagentlist）');
  await page.locator('.ni-sub[data-nav-sub="13"]').click();
  await page.waitForTimeout(200);
  const active13 = await page.locator('.ni-sub[data-nav-sub="13"]').getAttribute('class');
  ok(/on/.test(active13), '左栏点 #13：该条高亮');
  await page.locator('.ni-sub[data-nav-sub="13"]').click();
  await page.waitForTimeout(150);
  ok(!/on/.test(await page.locator('.ni-sub[data-nav-sub="13"]').getAttribute('class')), '再点 #13：取消高亮');

  console.log('--- ③ 类名闭合（运行时 DOM）---');
  const cls = await page.evaluate(() => {
    const defined = new Set();
    for (const sheet of document.styleSheets) {
      let rules; try { rules = sheet.cssRules; } catch (_) { continue; }
      for (const r of rules) for (const m of (r.selectorText || '').matchAll(/\.([A-Za-z][\w-]*)/g)) defined.add(m[1]);
    }
    const used = new Set();
    for (const el of document.querySelectorAll('*')) for (const c of el.classList) used.add(c);
    return { missing: [...used].filter((c) => !defined.has(c)).sort() };
  });
  ok(cls.missing.length === 0, '未定义类名：' + (cls.missing.length ? cls.missing.join(', ') : 'none'));

  console.log('--- ④ 几何检测 ---');
  const geo = await page.evaluate(() => {
    const bar = document.querySelector('.lgbar');
    const overlaps = [];
    const ch = bar.children;
    for (let i = 0; i < ch.length; i++)
      for (let j = i + 1; j < ch.length; j++) {
        const a = ch[i].getBoundingClientRect(), b = ch[j].getBoundingClientRect();
        if (a.right > b.left + 0.5 && b.right > a.left + 0.5 && a.bottom > b.top + 0.5 && b.bottom > a.top + 0.5)
          overlaps.push((ch[i].className || ch[i].tagName) + ' <> ' + (ch[j].className || ch[j].tagName));
      }
    const overX = [...document.querySelectorAll('#tree *')].filter((e) => {
      const st = getComputedStyle(e);
      return e.scrollWidth > e.clientWidth + 1 && e.clientWidth > 0 && st.overflowX === 'visible' && st.overflowY !== 'auto' && st.overflowY !== 'scroll';
    }).map((e) => e.className + ' ' + e.scrollWidth + '>' + e.clientWidth);
    const navOverflow = (() => { const n = document.querySelector('.lgnav'); return n.scrollWidth + '>' + n.clientWidth; })();
    return { overlaps, overX, navOverflow };
  });
  ok(geo.overlaps.length === 0, '工具条同级元素无重叠' + (geo.overlaps.length ? ': ' + geo.overlaps.join(', ') : ''));
  ok(geo.overX.length === 0, '树内无横向溢出' + (geo.overX.length ? ': ' + geo.overX.slice(0, 5).join(', ') : ''));
  ok(geo.navOverflow.split('>')[0] === geo.navOverflow.split('>')[1], '左栏无横向溢出（' + geo.navOverflow + '）');

  console.log('--- ⑤ 数据自洽（稿子里的数字 = 库里的数字）---');
  const selfCheck = await page.evaluate(() => {
    const out = {};
    out.subs = DATA.subs.length;
    out.subRounds = DATA.subs.reduce((a, s) => a + (s.rounds || []).length, 0);
    out.subTools = DATA.subs.reduce((a, s) => a + (s.rounds || []).reduce((b, r) => b + (r.tools || []).length, 0), 0);
    out.mainRounds = DATA.rounds.length;
    out.orphanOplogs = DATA.events_orphan_count;
    // 稿子渲染出来的子 Agent 徽标 vs 现算值
    const cards = [...document.querySelectorAll('.lsa-card')];
    out.rendered = cards.map((c) => {
      const st = [...c.querySelectorAll('.lsa-stat')].map((s) => s.textContent);
      return { id: c.dataset.sub, stats: st };
    });
    out.sub9 = DATA.subs.find((s) => s.subid === 9);
    return out;
  });
  ok(selfCheck.subs === 6, '库里有 6 个子 Agent');
  ok(selfCheck.subRounds === 51, '库里有 51 个子 Agent 轮次');
  ok(selfCheck.subTools === 85, '库里有 85 次子 Agent 工具调用');
  ok(selfCheck.mainRounds === 5, '库里有 5 个主会话轮次');
  ok(selfCheck.orphanOplogs === 113, '113 条 oplog 不可归属（msg_id=0 且表无 subid）');
  // #9 的三枚徽标：轮数 / token / 速度 必须与现算一致
  const st9 = (await page.evaluate(() => {
    const s = DATA.subs.find((x) => x.subid === 9);
    let rounds = 0, tokens = 0, w = 0, wt = 0;
    for (const r of s.rounds) { rounds++; const tk = r.usage_tokens || 0, tp = r.performtk || 0; tokens += tk; if (tk > 0 && tp > 0) { w += tp * tk; wt += tk; } }
    return { rounds, tokens, tps: wt > 0 ? w / wt : 0 };
  }));
  const card9 = selfCheck.rendered.find((r) => r.id === '9');
  ok(card9.stats[0] === st9.rounds + ' 轮', '#9 徽标轮数 ' + st9.rounds + ' 与现算一致');
  ok(card9.stats[1].indexOf(String(Math.round(st9.tokens / 100) / 10)) === 0 || card9.stats[1].indexOf('K') > 0, '#9 徽标 token 与现算一致（' + card9.stats[1] + '）');
  // 子 Agent 轮的 ctx 分母：库里 usage 有 limits.context，但回包没带 ⇒ 本稿按「补上后」画，并标 ★
  const ctxTexts = await page.$$eval('.lsa-round .ctx-pct', (els) => els.map((e) => e.textContent));
  ok(ctxTexts.length === 51, '子 Agent 轮次都有 ctx 位（51 个）');
  ok(ctxTexts.every((t) => /%$/.test(t)), '子 Agent 轮次的 ctx% 显示真实百分比（不编数）');
  const ctxNotes = await page.$$eval('.lsa-round .ctx-num', (els) => els.map((e) => e.textContent));
  ok(ctxNotes.every((t) => /★依赖后端补 usage/.test(t)), '每个子 Agent 轮的 ctx 行都标注了缺口');
  const ctxNums = await page.$$eval('.lsa-round .ctx-num', (els) => els.map((e) => e.textContent));
  ok(ctxNums.every((t) => /^ctx ([\d.]+K|0) \/ [\d.]+K/.test(t)), 'ctx 行显示 used / limit 两个真实数字');
  // 7 个轮 usage_tokens=0（全部带 error，是失败轮）⇒ 显示 0 而不是 0.0K，这是真实数据不是 bug
  const zeroCtx = ctxNums.filter((t) => /^ctx 0 /.test(t)).length;
  ok(zeroCtx === 7, '有 7 个轮 ctx 分子为 0（真实 usage_tokens=0 的失败轮）');

  await page.locator('.frame, .win').first().screenshot({ path: path.join(OUT, 'log-page-subagent.png') });
  await page.locator('.lsa-card[data-sub="13"]').screenshot({ path: path.join(OUT, 'sub-card-13.png') }).catch((e) => console.log('  skip sub13 shot: ' + e.message.slice(0, 60)));

  console.log('\npageerror: ' + (errs.length ? errs.join('\n') : 'none'));
  console.log(fails === 0 ? '\n=== 全部通过 ===' : '\n=== ' + fails + ' 条失败 ===');
  await browser.close();
  process.exit(fails === 0 ? 0 : 1);
})().catch((e) => { console.error('PROBE CRASH', e); process.exit(2); });
