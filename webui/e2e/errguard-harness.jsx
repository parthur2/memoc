// errguard-harness.jsx —— 错误边界 + Composer 发送路径的**真组件**挂载（供 errguard.test.mjs 驱动）。
// 按「真组件」原则：ErrorBoundary（components/shared）与 Composer（components/zone/col）都挂原组件，不复制渲染逻辑。
// 暴露两个测试口：window.__harness.unarm()（让必炸组件不再炸，验证「重试」能挂回子树）、window.__harness.calls()。
import React from 'react'
import { createRoot } from 'react-dom/client'
import { useEffect, useRef, useState } from 'react'
import ErrorBoundary from '../src/components/shared/ErrorBoundary'
import Composer from '../src/components/zone/col/Composer'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 必炸组件：渲染期抛错 ⇒ 验证「边界只降级本区域，兄弟内容还在」。
function MaybeBoom({ armed }) {
  if (armed) throw new Error('故意炸的（测试用）')
  return <div className="ok-box">子树恢复渲染</div>
}

// 挂载真组件：① 边界 A（无 resetKey，验「重试」按钮）；② 边界 B（有 resetKey，验自动恢复）；③ 真 Composer。
function Harness() {
  const [armed, setArmed] = useState(true)
  const [armedB, setArmedB] = useState(true)
  const [value, setValue] = useState('测试文本')
  const calls = useRef({ send: 0, images: 0, attachments: 0, lastText: '' })
  useEffect(() => {
    window.__harness = {
      unarm: () => setArmed(false),
      unarmB: () => setArmedB(false),
      calls: () => ({ ...calls.current }),
    }
  }, [])
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <div className="outside">边界外的兄弟内容</div>
            <ErrorBoundary label="测试区">
              <MaybeBoom armed={armed} />
            </ErrorBoundary>
            <ErrorBoundary label="自动恢复区" resetKey={armedB ? 'armed' : 'safe'}>
              <MaybeBoom armed={armedB} />
            </ErrorBoundary>
            <Composer
              value={value}
              onChange={setValue}
              onSend={(v) => { calls.current.send += 1; calls.current.lastText = v }}
              onStop={() => {}}
              busy={false}
              projectName="测试项目"
              models={[]}
              modelId={0}
              onModelChange={() => {}}
              onOpenModelSettings={() => {}}
              attachments={[{ id: 'a1', name: 'x.txt', path: 'C:/tmp/x.txt', size: 12 }]}
              onAttachmentsChange={() => { calls.current.attachments += 1 }}
              images={[]}
              onImagesChange={() => { calls.current.images += 1 }}
              onPickFiles={() => {}}
              pastes={[]}
              onPastesChange={() => {}}
              queueRows={[]}
            />
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
