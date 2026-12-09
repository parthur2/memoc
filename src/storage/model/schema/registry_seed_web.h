// registry_seed_web.h —— 内置网络工具 web_search 的配置种子（agent.tool.web.*）
// 全局段决定开关/上限/选路；engine 段一个引擎一条 keypath（agent.tool.web.engine.<id>.*）。
// 用 INSERT OR IGNORE：用户改过的值不被种子覆盖；新增引擎只需再插几行，不改代码。
#pragma once

namespace agent::storage::model::schema {

inline constexpr const char* kRegistrySeedWeb = R"SQL(
-- 内置网络工具 web_search 的默认配置（agent.tool.web.*）。
-- 全局段决定开关/上限/选路；engine 段一个引擎一条 keypath（agent.tool.web.engine.<id>.*）。
-- 用 INSERT OR IGNORE：用户改过的值不被种子覆盖；新增引擎只需再插几行，不改代码。
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '网络工具总开关（1=启用 web_search）', 'enabled', '1',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'auto 未命中时使用的默认引擎', 'default_engine', 'bing',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '自动选路：匹配词=引擎id，逗号分隔', 'auto_routes', 'github=github,huggingface=hf,hf=hf,modelscope=modelscope,npm=npm',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '单次请求超时（秒）', 'timeout_sec', '15',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '响应体上限（KB）', 'max_response_kb', '512',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '默认返回条数', 'max_results', '5',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '单条摘要最大字符数', 'max_snippet_chars', '300',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'search 模式是否校验 HTTPS 证书（fetch 模式恒开）', 'verify_ssl', '0',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'fetch 模式下载上限（KB）', 'fetch_max_kb', '512',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'fetch 模式正文最大字符数', 'fetch_max_chars', '20000',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'fetch 域名白名单（逗号分隔，空=任意公网）', 'fetch_allow_hosts', '',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', 'fetch 是否允许内网地址（1=允许，防 SSRF，默认 0）', 'fetch_allow_private', '0',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web', '同引擎两次请求最小间隔（毫秒，防限流）', 'engine_min_interval_ms', '1000',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：bing（RSS，结构稳定，不随页面改版）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.bing', '必应（RSS 通道）', 'type', 'rss',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.bing', '必应（RSS 通道）', 'endpoint', 'https://www.bing.com/search?format=rss&q={query}&count={count}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：bing_cn（国内版 RSS）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.bing_cn', '必应国内版（RSS 通道）', 'type', 'rss',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.bing_cn', '必应国内版（RSS 通道）', 'endpoint', 'https://cn.bing.com/search?format=rss&q={query}&count={count}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：baidu（HTML；无 Cookie 时可能降级，需在 headers 里补 Cookie）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'type', 'html',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'endpoint', 'https://www.baidu.com/s?wd={query}&rn={count}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'item_pattern', '<div[^>]*class="[^"]*c-container[^"]*"[\s\S]*?(?=<div[^>]*class="[^"]*c-container|$)',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'title_regex', '<h3[^>]*>[\s\S]{0,400}?<a[^>]*>([^<]{1,200})</a>',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'url_regex', '"mu":"([^"]+)"',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.baidu', '百度（HTML 解析）', 'snippet_regex', '<div[^>]*class="[^"]*c-abstract[^"]*"[^>]*>([\s\S]{0,600}?)</div>',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：sogou（HTML；二次请求会被限流，engine_min_interval_ms 别调太小）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'type', 'html',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'endpoint', 'https://www.sogou.com/web?query={query}&num={count}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'item_pattern', '<div class="vrwrap"[\s\S]*?(?=<div class="vrwrap"|</body>)',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'title_regex', '<h3[^>]*class="[^"]*vr-title[^"]*"[\s\S]{0,300}?<a[^>]*>([\s\S]{0,200}?)</a>',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'url_regex', '<h3[^>]*class="[^"]*vr-title[^"]*"[\s\S]{0,300}?href="([^"]+)"',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.sogou', '搜狗（HTML 解析）', 'snippet_regex', 'class="[^"]*str_info[^"]*"[^>]*>([\s\S]{0,600}?)</',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：google（HTML；页面结构常变，属尽力而为）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'type', 'html',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'endpoint', 'https://www.google.com/search?q={query}&num={count}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'item_pattern', '<div class="g"[\s\S]*?(?=<div class="g"|</body>)',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'title_regex', '<h3[^>]*>([\s\S]{0,300}?)</h3>',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'url_regex', '<h3[^>]*>[\s\S]{0,300}?<a[^>]*href="([^"]+)"',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.google', 'Google（HTML 解析，尽力而为）', 'snippet_regex', '<div[^>]*class="[^"]*VwiC3b[^"]*"[^>]*>([\s\S]{0,600}?)</div>',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：github（JSON 官方 API）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'type', 'json',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'endpoint', 'https://api.github.com/search/repositories',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'query_param', 'q',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'results_path', 'items',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'title_field', 'full_name',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'url_field', 'html_url',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'snippet_field', 'description',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'extra_fields', 'stars=stargazers_count,forks=forks_count,lang=language',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'count_param', 'per_page',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.github', 'GitHub 仓库搜索（官方 API）', 'headers', 'Accept: application/vnd.github+json
User-Agent: memoc-web-search',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：hf（HuggingFace 国内镜像；直连 huggingface.co 超时时走这个）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'type', 'json',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'endpoint', 'https://hf-mirror.com/api/models',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'query_param', 'search',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'title_field', 'id',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'url_field', 'id',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'url_prefix', 'https://huggingface.co/',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'extra_fields', 'downloads=downloads,likes=likes,pipeline=pipeline_tag',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf', 'HuggingFace 模型（国内镜像 hf-mirror.com）', 'count_param', 'limit',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：hf_official（HuggingFace 官方；能直连的机器用）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'type', 'json',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'endpoint', 'https://huggingface.co/api/models',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'query_param', 'search',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'title_field', 'id',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'url_field', 'id',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'url_prefix', 'https://huggingface.co/',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'extra_fields', 'downloads=downloads,likes=likes,pipeline=pipeline_tag',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.hf_official', 'HuggingFace 官方（需能直连 huggingface.co）', 'count_param', 'limit',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：modelscope（魔搭模型；需要 api_key token，填 agent.tool.web.engine.modelscope.api_key）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'type', 'json',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'method', 'POST',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'endpoint', 'https://www.modelscope.cn/api/v1/models',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'body', '{"PageSize":{count},"PageNumber":1,"Name":"{query_raw}","SortBy":"Default","Target":""}',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'results_path', 'Data.Models',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'title_field', 'Name',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'url_field', 'Path',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'url_prefix', 'https://www.modelscope.cn/models/',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'snippet_field', 'ChineseName',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'auth_header', 'Authorization',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.modelscope', '魔搭 ModelScope 模型（需 token）', 'auth_prefix', 'Bearer ',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
-- 引擎：npm（npm registry 搜索）
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'type', 'json',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'endpoint', 'https://registry.npmjs.org/-/v1/search',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'query_param', 'text',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'results_path', 'objects',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'title_field', 'package.name',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'url_field', 'package.links.npm',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'snippet_field', 'package.description',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'extra_fields', 'version=package.version,date=package.date',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
INSERT OR IGNORE INTO agent_config(keypath, "desc", keyname, val, createtime, lastupdate)
  VALUES ('agent.tool.web.engine.npm', 'npm 包搜索', 'count_param', 'size',
          CAST(strftime('%s','now') AS INTEGER)*1000, CAST(strftime('%s','now') AS INTEGER)*1000);
)SQL";

}  // namespace agent::storage::model::schema
