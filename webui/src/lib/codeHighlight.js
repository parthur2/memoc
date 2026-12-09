// codeHighlight.js —— 代码高亮（highlight.js **core** + 按需注册语言）。
// 未注册 / 查不到的语言 ⇒ 返回 null（调用方按纯文本渲染，**不报错、不猜**）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import hljs from 'highlight.js/lib/core'

import langC from 'highlight.js/lib/languages/c'
import langCpp from 'highlight.js/lib/languages/cpp'
import langCsharp from 'highlight.js/lib/languages/csharp'
import langJavascript from 'highlight.js/lib/languages/javascript'
import langTypescript from 'highlight.js/lib/languages/typescript'
import langPython from 'highlight.js/lib/languages/python'
import langPhp from 'highlight.js/lib/languages/php'
import langGo from 'highlight.js/lib/languages/go'
import langRust from 'highlight.js/lib/languages/rust'
import langJava from 'highlight.js/lib/languages/java'
import langKotlin from 'highlight.js/lib/languages/kotlin'
import langSwift from 'highlight.js/lib/languages/swift'
import langScala from 'highlight.js/lib/languages/scala'
import langDart from 'highlight.js/lib/languages/dart'
import langGroovy from 'highlight.js/lib/languages/groovy'
import langElixir from 'highlight.js/lib/languages/elixir'
import langErlang from 'highlight.js/lib/languages/erlang'
import langHaskell from 'highlight.js/lib/languages/haskell'
import langJulia from 'highlight.js/lib/languages/julia'
import langClojure from 'highlight.js/lib/languages/clojure'
import langRuby from 'highlight.js/lib/languages/ruby'
import langPerl from 'highlight.js/lib/languages/perl'
import langLua from 'highlight.js/lib/languages/lua'
import langR from 'highlight.js/lib/languages/r'
import langFortran from 'highlight.js/lib/languages/fortran'
import langObjectivec from 'highlight.js/lib/languages/objectivec'
import langBash from 'highlight.js/lib/languages/bash'
import langPowershell from 'highlight.js/lib/languages/powershell'
import langDos from 'highlight.js/lib/languages/dos'
import langXml from 'highlight.js/lib/languages/xml'
import langCss from 'highlight.js/lib/languages/css'
import langScss from 'highlight.js/lib/languages/scss'
import langLess from 'highlight.js/lib/languages/less'
import langJson from 'highlight.js/lib/languages/json'
import langYaml from 'highlight.js/lib/languages/yaml'
import langIni from 'highlight.js/lib/languages/ini'
import langSql from 'highlight.js/lib/languages/sql'
import langMarkdown from 'highlight.js/lib/languages/markdown'
import langDockerfile from 'highlight.js/lib/languages/dockerfile'
import langMakefile from 'highlight.js/lib/languages/makefile'
import langDiff from 'highlight.js/lib/languages/diff'
import langGraphql from 'highlight.js/lib/languages/graphql'
import langProtobuf from 'highlight.js/lib/languages/protobuf'
import langCmake from 'highlight.js/lib/languages/cmake'
import langVim from 'highlight.js/lib/languages/vim'
import langLatex from 'highlight.js/lib/languages/latex'
import langNginx from 'highlight.js/lib/languages/nginx'
import langX86asm from 'highlight.js/lib/languages/x86asm'

// 注册的语言表（键 = highlight.js 语言名，值 = 它的定义函数）。
const LANGS = {
  c: langC, cpp: langCpp, csharp: langCsharp,
  javascript: langJavascript, typescript: langTypescript,
  python: langPython, php: langPhp, go: langGo, rust: langRust,
  java: langJava, kotlin: langKotlin, swift: langSwift, scala: langScala, dart: langDart,
  groovy: langGroovy, elixir: langElixir, erlang: langErlang, haskell: langHaskell,
  julia: langJulia, clojure: langClojure, ruby: langRuby, perl: langPerl, lua: langLua,
  r: langR, fortran: langFortran, objectivec: langObjectivec,
  bash: langBash, powershell: langPowershell, dos: langDos,
  xml: langXml, css: langCss, scss: langScss, less: langLess,
  json: langJson, yaml: langYaml, ini: langIni, sql: langSql, markdown: langMarkdown,
  dockerfile: langDockerfile, makefile: langMakefile, diff: langDiff,
  graphql: langGraphql, protobuf: langProtobuf, cmake: langCmake, vim: langVim,
  latex: langLatex, nginx: langNginx, 'x86asm': langX86asm,
}
for (const [name, def] of Object.entries(LANGS)) hljs.registerLanguage(name, def)

// 高亮一段代码 → HTML 字符串（**不含** <pre> 外壳，调用方自己包）。
// 语言未知 / 高亮失败 ⇒ 返回 null（调用方按纯文本渲染，**不假装高亮**）。
export function highlightCode(code, lang) {
  const l = String(lang || '').toLowerCase()
  if (!l || !LANGS[l]) return null
  try {
    return hljs.highlight(String(code || ''), { language: l, ignoreIllegals: true }).value
  } catch (_) {
    return null
  }
}

// 该语言是否已注册（前端契约测试用：确保映射表里的语言都真的能高亮）。
export function hasLang(lang) {
  return !!LANGS[String(lang || '').toLowerCase()]
}
