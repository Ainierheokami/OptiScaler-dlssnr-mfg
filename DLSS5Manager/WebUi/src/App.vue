<script setup>
import { computed, nextTick, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import appIcon from './assets/app-icon.svg'
import {
  Box,
  CircleCheckFilled,
  FirstAidKit,
  CopyDocument,
  Delete,
  Document,
  Download,
  FolderOpened,
  InfoFilled,
  ArrowDown,
  Close,
  Setting,
  FullScreen,
  Minus,
  Plus,
  Refresh,
  RefreshLeft,
  Search,
  Upload,
  WarningFilled
} from '@element-plus/icons-vue'

const proxyOptions = [
  'dxgi.dll',
  'winmm.dll',
  'version.dll',
  'd3d12.dll',
  'dbghelp.dll',
  'wininet.dll',
  'winhttp.dll',
  'nvapi64.dll',
  'nvngx.dll'
]

const emptyState = () => ({
  busy: false,
  maximized: false,
  games: [],
  selectedGameId: null,
  selectedGame: null,
  package: null,
  guidance: '先选择一个 OptiScaler 更新包，再添加游戏。',
  diagnostics: { lastPath: null, lastGame: null },
  logs: [],
  can: {
    installCurrent: false,
    installAll: false,
    restore: false,
    proxy: false,
    openFolder: false,
    remove: false,
    uninstall: false,
    diagnose: false
  }
})

const state = reactive(emptyState())
const proxyDialogVisible = ref(false)
const proxyDraft = ref('dxgi.dll')
const bridgeAvailable = ref(false)
const gameQuery = ref('')
const pendingAction = ref('')
const logView = ref(null)
// The log is reference material, not something to read on every visit: it stays folded to its
// latest line until asked for.
const logOpen = ref(false)
const diagnosticsOptions = reactive({ eventHours: 24, includeDumps: true, configureLocalDumps: false })
const eventWindowOptions = [
  { value: 1, label: '最近 1 小时' },
  { value: 24, label: '最近 24 小时' },
  { value: 72, label: '最近 3 天' },
  { value: 168, label: '最近 7 天' }
]

// heokami-052 -> 52. Versions that do not end in a number cannot be ordered, only told apart.
function versionNumber(version) {
  const match = /(\d+)\s*$/.exec(version || '')
  return match ? Number(match[1]) : null
}

// How a game's installed build relates to the loaded package:
// 'none' (not installed), 'same', 'older' (package is newer), 'newer' (package is older), 'different'.
function versionRelation(game) {
  if (!game?.installedVersion) return 'none'
  if (!state.package) return 'unknown'
  if (game.installedVersion === state.package.version) return 'same'
  const installed = versionNumber(game.installedVersion)
  const offered = versionNumber(state.package.version)
  if (installed === null || offered === null || installed === offered) return 'different'
  return installed < offered ? 'older' : 'newer'
}

function gameStatusText(game) {
  if (game.exists === false) return '游戏目录不存在'
  return game.installedVersion || '尚未安装 OptiScaler'
}

// A stable colour and initial per game, so the list can be scanned by shape instead of by reading.
function avatarStyle(name) {
  let hue = 0
  for (const ch of name || '') hue = (hue * 31 + ch.codePointAt(0)) % 360
  return { '--hue': hue }
}

function avatarText(name) {
  return Array.from((name || '?').trim())[0]?.toUpperCase() || '?'
}

function formatTime(value) {
  if (!value) return '—'
  const date = new Date(value)
  if (Number.isNaN(date.getTime())) return '—'
  const pad = number => String(number).padStart(2, '0')
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}`
}

function logLineClass(line) {
  if (/失败|错误|无法|不存在/.test(line)) return 'is-error'
  if (/尚未|请/.test(line)) return ''
  if (/完成|已载入|已准备|已添加|已恢复|已卸载/.test(line)) return 'is-ok'
  return ''
}

const selectedGame = computed(() => state.selectedGame || state.games.find(game => game.id === state.selectedGameId) || null)
const logsText = computed(() => state.logs.join('\n'))
const lastLogLine = computed(() => state.logs.length ? state.logs[state.logs.length - 1] : '')
const selectedRelation = computed(() => versionRelation(selectedGame.value))
const outdatedGameCount = computed(() => state.games.filter(game => versionRelation(game) === 'older').length)
const proxyPending = computed(() => {
  const game = selectedGame.value
  return Boolean(game?.managedProxyName && game.proxyName && game.managedProxyName.toLowerCase() !== game.proxyName.toLowerCase())
})
const installLabel = computed(() => {
  const relation = selectedRelation.value
  if (!state.package || !selectedGame.value) return '安装 / 更新当前游戏'
  if (relation === 'none') return `安装 ${state.package.version}`
  if (relation === 'same') return '重新安装当前版本'
  if (relation === 'newer') return `回退到 ${state.package.version}`
  return `更新到 ${state.package.version}`
})
const statusPill = computed(() => {
  const game = selectedGame.value
  if (!game) return { tone: 'is-muted', text: '未安装' }
  if (game.exists === false) return { tone: 'is-danger', text: '目录不存在' }
  switch (selectedRelation.value) {
    case 'none': return { tone: 'is-muted', text: '未安装' }
    case 'older': return { tone: 'is-warn', text: '可更新' }
    case 'newer': return { tone: 'is-warn', text: '比更新包新' }
    case 'different': return { tone: 'is-warn', text: '与更新包不同' }
    case 'unknown': return { tone: 'is-ready', text: '已安装' }
    default: return { tone: 'is-ready', text: '已是更新包版本' }
  }
})
// First-run guidance ends once a package is loaded and at least one game is installed. Deliberately
// not tied to the selected game, so clicking an uninstalled game does not bring the hint back.
const onboardingDone = computed(() => packageReady.value && state.games.length > 0 && installedGameCount.value > 0)
const packageReady = computed(() => Boolean(state.package))
const filteredGames = computed(() => {
  const query = gameQuery.value.trim().toLocaleLowerCase()
  if (!query) return state.games
  return state.games.filter(game => `${game.name} ${game.path}`.toLocaleLowerCase().includes(query))
})
const installedGameCount = computed(() => state.games.filter(game => game.installedVersion).length)
const backupGameCount = computed(() => state.games.filter(game => game.hasBackup).length)
// The three cards are the three steps. The first one not yet done is highlighted as "next".
const activeStepIndex = computed(() => {
  if (!packageReady.value) return 0
  if (!state.games.length) return 1
  if (installedGameCount.value === 0) return 2
  return -1
})

function send(type, payload = {}) {
  if (!bridgeAvailable.value) {
    ElMessage.info('预览模式：请从 DLSS5Manager.exe 打开此页面。')
    return
  }
  window.chrome.webview.postMessage({ type, ...payload })
}

// Remembers which button started the work so only that button shows a spinner.
function run(type, payload = {}) {
  pendingAction.value = type
  send(type, payload)
}

function isRunning(...types) {
  return state.busy && types.includes(pendingAction.value)
}

async function copyLog() {
  if (!state.logs.length) return
  try {
    await navigator.clipboard.writeText(logsText.value)
    ElMessage.success('日志已复制到剪贴板')
  } catch {
    ElMessage.error('无法访问剪贴板')
  }
}

watch(logOpen, async open => {
  if (!open) return
  await nextTick()
  if (logView.value) logView.value.scrollTop = logView.value.scrollHeight
})

watch(() => state.logs.length, async () => {
  await nextTick()
  if (logView.value) logView.value.scrollTop = logView.value.scrollHeight
})

function applyMessage(event) {
  const message = typeof event.data === 'string' ? JSON.parse(event.data) : event.data
  if (!message) return
  if (message.type === 'state') {
    Object.assign(state, message.state)
  } else if (message.type === 'toast') {
    ElMessage({
      message: message.message,
      type: message.level || 'info',
      duration: message.level === 'error' ? 5000 : 3200,
      showClose: true
    })
  }
}

function chooseGame(id) {
  send('selectGame', { gameId: id })
}

function windowAction(action) {
  send('windowControl', { action })
}

function beginWindowDrag(event) {
  if (event.button === 0) send('windowDrag')
}

function toggleWindowSize() {
  windowAction('maximize')
}

function openProxyDialog() {
  if (!selectedGame.value) return
  proxyDraft.value = selectedGame.value.proxyName || 'dxgi.dll'
  proxyDialogVisible.value = true
}

function saveProxy() {
  if (!selectedGame.value) return
  run('setProxy', { gameId: selectedGame.value.id, proxyName: proxyDraft.value })
  proxyDialogVisible.value = false
}

async function confirmRemove() {
  if (!selectedGame.value) return
  try {
    await ElMessageBox.confirm(
      `从管理器移除“${selectedGame.value.name}”记录？游戏文件不会被删除。`,
      '移除游戏记录',
      { type: 'warning', confirmButtonText: '移除记录', cancelButtonText: '取消' }
    )
    send('removeGame', { gameId: selectedGame.value.id })
  } catch {
    // User cancelled the confirmation.
  }
}

async function confirmInstallAll() {
  if (!state.can.installAll) return
  try {
    await ElMessageBox.confirm(
      '管理器会先为每个有效游戏创建备份，再复制当前更新包。',
      '确认批量更新',
      { type: 'info', confirmButtonText: '开始更新', cancelButtonText: '取消' }
    )
    run('installAll')
  } catch {
    // User cancelled the confirmation.
  }
}

async function confirmRestore() {
  if (!selectedGame.value) return
  try {
    await ElMessageBox.confirm(
      `恢复“${selectedGame.value.name}”安装前的文件？当前 OptiScaler 文件会被移除或覆盖。`,
      '恢复最近一次备份',
      { type: 'warning', confirmButtonText: '恢复', cancelButtonText: '取消' }
    )
    run('restore', { gameId: selectedGame.value.id })
  } catch {
    // User cancelled the confirmation.
  }
}

async function collectDiagnostics() {
  if (!selectedGame.value || !state.can.diagnose) return
  if (diagnosticsOptions.configureLocalDumps) {
    try {
      await ElMessageBox.confirm(
        '将为该游戏的可执行文件开启 Windows 崩溃转储（仅写入当前用户的注册表，最多保留 5 个完整转储）。开启后需要再复现一次崩溃，然后重新收集。',
        '开启崩溃转储记录',
        { type: 'info', confirmButtonText: '开启并收集', cancelButtonText: '取消' }
      )
    } catch {
      return
    }
  }
  logOpen.value = true
  run('collectDiagnostics', { gameId: selectedGame.value.id, ...diagnosticsOptions })
}

async function confirmUninstall() {
  if (!selectedGame.value || !state.can.uninstall) return
  try {
    await ElMessageBox.confirm(
      `卸载“${selectedGame.value.name}”中的 OptiScaler？管理器会移除自己安装的文件，并尽量恢复安装前的文件；游戏本体和游戏记录会保留。`,
      '卸载 OptiScaler',
      { type: 'warning', confirmButtonText: '卸载', cancelButtonText: '取消' }
    )
    run('uninstall', { gameId: selectedGame.value.id })
  } catch {
    // User cancelled the confirmation.
  }
}

onMounted(() => {
  bridgeAvailable.value = Boolean(window.chrome?.webview)
  if (bridgeAvailable.value) {
    window.chrome.webview.addEventListener('message', applyMessage)
    send('ready')
  }
})

onUnmounted(() => {
  if (bridgeAvailable.value) window.chrome.webview.removeEventListener('message', applyMessage)
})
</script>

<template>
  <el-config-provider namespace="el">
    <div class="app-shell" :class="{ 'is-busy': state.busy }">
      <header class="titlebar" @pointerdown="beginWindowDrag" @dblclick="toggleWindowSize">
        <div class="titlebar-brand">
          <img class="brand-mark" :src="appIcon" alt="" draggable="false" />
          <strong>DLSS 5 Manager</strong>
        </div>
        <div class="titlebar-status">
          <span v-if="state.busy" class="chip is-warn"><span class="dot is-pulse"></span>正在处理</span>
          <span v-else-if="state.package" class="chip is-ready" :title="state.package.source"><span class="dot"></span>更新包 {{ state.package.version }}</span>
          <span v-else class="chip is-muted"><span class="dot"></span>未载入更新包</span>
        </div>
        <div class="window-actions">
          <button class="window-action" type="button" aria-label="最小化" title="最小化" @pointerdown.stop @dblclick.stop @click.stop="windowAction('minimize')">
            <el-icon><Minus /></el-icon>
          </button>
          <button class="window-action" type="button" :aria-label="state.maximized ? '还原' : '最大化'" :title="state.maximized ? '还原' : '最大化'" @pointerdown.stop @dblclick.stop @click.stop="toggleWindowSize">
            <el-icon><CopyDocument v-if="state.maximized" /><FullScreen v-else /></el-icon>
          </button>
          <button class="window-action is-close" type="button" aria-label="关闭" title="关闭" @pointerdown.stop @dblclick.stop @click.stop="windowAction('close')">
            <el-icon><Close /></el-icon>
          </button>
        </div>
      </header>

      <aside class="sidebar">
        <div class="sidebar-head">
          <h2>游戏 <span class="count">{{ state.games.length }}</span></h2>
          <el-button type="primary" size="small" :icon="Plus" :disabled="state.busy" @click="send('addGame')">添加</el-button>
        </div>

        <el-input
          v-if="state.games.length > 3"
          v-model="gameQuery"
          class="game-search"
          clearable
          :prefix-icon="Search"
          aria-label="搜索游戏"
          placeholder="搜索名称或路径"
        />

        <div class="game-list">
          <button
            v-for="game in filteredGames"
            :key="game.id"
            class="game-item"
            :class="{ 'is-selected': game.id === state.selectedGameId, 'is-missing': game.exists === false }"
            :title="game.path"
            :aria-current="game.id === state.selectedGameId ? 'true' : undefined"
            type="button"
            @click="chooseGame(game.id)"
          >
            <span class="avatar" :style="avatarStyle(game.name)">{{ avatarText(game.name) }}</span>
            <span class="game-copy">
              <strong>{{ game.name }}</strong>
              <small>{{ gameStatusText(game) }}</small>
            </span>
            <span v-if="game.exists === false" class="badge is-danger">缺失</span>
            <span v-else-if="versionRelation(game) === 'older'" class="badge is-warn" :title="`可更新到 ${state.package?.version}`">可更新</span>
            <el-icon v-else-if="versionRelation(game) === 'same'" class="game-ok" title="已是更新包版本"><CircleCheckFilled /></el-icon>
          </button>

          <div v-if="!state.games.length" class="list-empty">
            <span class="list-empty-icon"><el-icon><FolderOpened /></el-icon></span>
            <strong>还没有游戏</strong>
            <span>点击“添加”，选择游戏实际运行的 EXE。</span>
          </div>
          <div v-else-if="!filteredGames.length" class="list-empty">
            <strong>没有匹配的游戏</strong>
            <span>换个名称或路径关键词试试。</span>
          </div>
        </div>

        <div v-if="state.games.length" class="sidebar-foot">
          <div><strong>{{ installedGameCount }}</strong><span>已安装</span></div>
          <div><strong>{{ backupGameCount }}</strong><span>有备份</span></div>
          <div :class="{ 'is-warn': outdatedGameCount > 0 }"><strong>{{ outdatedGameCount }}</strong><span>可更新</span></div>
        </div>
      </aside>

      <main class="content">
        <div class="content-inner">
          <p v-if="!onboardingDone" class="guide">
            <el-icon><InfoFilled /></el-icon>
            <span>按 1 → 2 → 3 的顺序完成即可，高亮的卡片是下一步。</span>
          </p>

          <!-- Reading order follows the task: what gets installed, where it goes, what to do, what happened. -->
          <section class="card" :class="{ 'is-next': activeStepIndex === 0 }" aria-labelledby="sec-package">
            <header class="card-head">
              <div>
                <h3 id="sec-package"><span class="sec-no">1</span>更新包</h3>
                <p>要安装的 OptiScaler 版本，所有游戏共用。</p>
              </div>
              <span v-if="state.package" class="chip is-ready"><el-icon><CircleCheckFilled /></el-icon>已载入</span>
              <span v-else class="chip is-warn"><el-icon><WarningFilled /></el-icon>尚未载入</span>
            </header>
            <div class="package-row">
              <div class="package-info">
                <span class="package-icon" :class="{ 'is-ready': state.package }"><el-icon><Box /></el-icon></span>
                <div>
                  <strong>{{ state.package ? state.package.displayName : '还没有选择更新包' }}</strong>
                  <p class="path" :title="state.package?.source">{{ state.package ? state.package.source : '从右侧选择一种来源' }}</p>
                </div>
              </div>
              <div class="button-row">
                <el-button :type="state.package ? 'default' : 'primary'" :icon="Document" :loading="isRunning('selectPackage')" :disabled="state.busy" @click="run('selectPackage')">选择 ZIP</el-button>
                <el-button :icon="FolderOpened" :loading="isRunning('selectPackageFolder')" :disabled="state.busy" @click="run('selectPackageFolder')">选择目录</el-button>
                <el-button :icon="Download" :loading="isRunning('downloadLatest')" :disabled="state.busy" @click="run('downloadLatest')">下载最新</el-button>
              </div>
            </div>
          </section>

          <section class="card" :class="{ 'is-next': activeStepIndex === 1 }" aria-labelledby="sec-game">
            <header class="card-head">
              <div>
                <h3 id="sec-game"><span class="sec-no">2</span>当前游戏</h3>
                <p>在左侧列表中切换；下面是它现在的安装状态。</p>
              </div>
              <span v-if="selectedGame" class="chip" :class="statusPill.tone">
                <el-icon v-if="statusPill.tone === 'is-ready'"><CircleCheckFilled /></el-icon>
                <el-icon v-else-if="statusPill.tone === 'is-muted'"><InfoFilled /></el-icon>
                <el-icon v-else><WarningFilled /></el-icon>
                {{ statusPill.text }}
              </span>
            </header>

            <template v-if="selectedGame">
              <div class="game-head">
                <span class="avatar is-large" :style="avatarStyle(selectedGame.name)">{{ avatarText(selectedGame.name) }}</span>
                <div class="game-title">
                  <h2>{{ selectedGame.name }}</h2>
                  <p class="path" :title="selectedGame.path">{{ selectedGame.path }}</p>
                </div>
              </div>
              <dl class="facts">
                <div>
                  <dt>已安装版本</dt>
                  <dd>{{ selectedGame.installedVersion || '未安装' }}</dd>
                </div>
                <div>
                  <dt>更新包版本</dt>
                  <dd :class="{ 'is-accent': selectedRelation === 'older' || selectedRelation === 'none' }">{{ state.package?.version || '未载入' }}</dd>
                </div>
                <div>
                  <dt>代理 DLL</dt>
                  <dd>{{ selectedGame.managedProxyName || selectedGame.proxyName }}</dd>
                </div>
                <div>
                  <dt>上次更新</dt>
                  <dd>{{ formatTime(selectedGame.lastUpdated) }}</dd>
                </div>
              </dl>
              <p v-if="proxyPending" class="note is-warn">
                <el-icon><InfoFilled /></el-icon>
                代理已改为 {{ selectedGame.proxyName }}，下次安装 / 更新时生效（当前仍是 {{ selectedGame.managedProxyName }}）。
              </p>
            </template>
            <div v-else class="empty-block">
              <span class="list-empty-icon"><el-icon><FolderOpened /></el-icon></span>
              <div>
                <strong>还没有添加游戏</strong>
                <p>选择游戏实际运行的 EXE，管理器会记住它的目录。</p>
              </div>
              <el-button type="primary" :icon="Plus" :disabled="state.busy" @click="send('addGame')">添加游戏</el-button>
            </div>
          </section>

          <section class="card" :class="{ 'is-next': activeStepIndex === 2 }" aria-labelledby="sec-actions">
            <header class="card-head">
              <div>
                <h3 id="sec-actions"><span class="sec-no">3</span>操作</h3>
                <p>{{ state.guidance }}</p>
              </div>
            </header>
            <div class="action-groups">
              <div class="action-group">
                <h4>安装与更新</h4>
                <p>先备份被替换的文件，再复制更新包；已有的 OptiScaler.ini 会保留。</p>
                <div class="button-row">
                  <el-button type="primary" class="install-button" :icon="Upload" :disabled="!state.can.installCurrent || state.busy" :loading="isRunning('installCurrent')" @click="run('installCurrent', { gameId: selectedGame?.id })">
                    {{ installLabel }}
                  </el-button>
                  <el-button :icon="Refresh" :disabled="!state.can.installAll || state.busy" :loading="isRunning('installAll')" @click="confirmInstallAll">更新全部游戏</el-button>
                </div>
              </div>
              <div class="action-group">
                <h4>维护</h4>
                <p>不改变已安装的版本。</p>
                <div class="button-row">
                  <el-button :icon="Setting" :disabled="!state.can.proxy || state.busy" @click="openProxyDialog">修改代理 DLL</el-button>
                  <el-button :icon="FolderOpened" :disabled="!state.can.openFolder || state.busy" @click="send('openFolder', { gameId: selectedGame?.id })">打开游戏目录</el-button>
                </div>
              </div>
              <div class="action-group is-danger">
                <h4>撤销与移除</h4>
                <p>执行前都会再次确认；游戏本体不会被删除。</p>
                <div class="button-row">
                  <el-button :icon="RefreshLeft" :disabled="!state.can.restore || state.busy" :loading="isRunning('restore')" @click="confirmRestore">恢复备份</el-button>
                  <el-button type="warning" plain :icon="Delete" :disabled="!state.can.uninstall || state.busy" :loading="isRunning('uninstall')" @click="confirmUninstall">卸载 OptiScaler</el-button>
                  <el-button type="danger" plain :icon="Close" :disabled="!state.can.remove || state.busy" @click="confirmRemove">移除记录</el-button>
                </div>
              </div>
            </div>
          </section>

          <section class="card" aria-labelledby="sec-diagnostics">
            <header class="card-head">
              <div>
                <h3 id="sec-diagnostics"><span class="sec-no is-icon"><el-icon><FirstAidKit /></el-icon></span>故障诊断</h3>
                <p>游戏崩溃或画面异常时，把日志、配置、显卡与系统事件、崩溃转储打包成一个 ZIP，用于反馈问题。</p>
              </div>
            </header>
            <div class="diagnostics-row">
              <div class="diagnostics-options">
                <label class="field">
                  <span>事件范围</span>
                  <el-select v-model="diagnosticsOptions.eventHours" class="window-select" :disabled="state.busy">
                    <el-option v-for="option in eventWindowOptions" :key="option.value" :label="option.label" :value="option.value" />
                  </el-select>
                </label>
                <el-checkbox v-model="diagnosticsOptions.includeDumps" :disabled="state.busy">包含已有的崩溃转储</el-checkbox>
                <el-checkbox v-model="diagnosticsOptions.configureLocalDumps" :disabled="state.busy">开启崩溃转储记录</el-checkbox>
              </div>
              <div class="button-row">
                <el-button type="primary" plain :icon="FirstAidKit" :disabled="!state.can.diagnose || state.busy" :loading="isRunning('collectDiagnostics')" @click="collectDiagnostics">收集诊断包</el-button>
                <el-button :icon="FolderOpened" :disabled="state.busy" @click="send('revealDiagnostics')">{{ state.diagnostics?.lastPath ? '显示诊断包' : '打开诊断目录' }}</el-button>
              </div>
            </div>
            <p class="note">
              <el-icon><InfoFilled /></el-icon>
              <span v-if="state.diagnostics?.lastPath">最近一次：{{ state.diagnostics.lastGame }} · <span class="path-inline" :title="state.diagnostics.lastPath">{{ state.diagnostics.lastPath }}</span></span>
              <span v-else>针对左侧选中的游戏。用户名、电脑名和游戏路径会自动脱敏；管理器不会上传任何内容。没有转储时，勾选“开启崩溃转储记录”，复现崩溃后再收集一次。</span>
            </p>
          </section>

          <section class="card log-card" :class="{ 'is-open': logOpen }" aria-labelledby="sec-log">
            <div class="log-head">
              <button class="log-toggle" type="button" :aria-expanded="logOpen" aria-controls="log-view" @click="logOpen = !logOpen">
                <el-icon class="log-caret"><ArrowDown /></el-icon>
                <h3 id="sec-log">操作日志</h3>
                <span v-if="!logOpen" class="log-preview" :class="logLineClass(lastLogLine)">{{ lastLogLine || '暂无记录' }}</span>
              </button>
              <div v-if="logOpen" class="button-row">
                <el-button text size="small" :icon="CopyDocument" :disabled="!state.logs.length" @click="copyLog">复制</el-button>
                <el-button text size="small" :icon="Delete" :disabled="!state.logs.length" @click="send('clearLog')">清空</el-button>
              </div>
              <span v-else-if="state.logs.length" class="count">{{ state.logs.length }}</span>
            </div>
            <div v-show="logOpen" id="log-view" ref="logView" class="log-view" role="log" aria-live="polite" tabindex="0">
              <p v-if="!state.logs.length" class="log-empty">完成操作后，详细日志会显示在这里。</p>
              <p v-for="(line, index) in state.logs" :key="index" class="log-line" :class="logLineClass(line)">{{ line }}</p>
            </div>
          </section>

          <footer class="content-foot">所有文件只在本机处理</footer>
        </div>
      </main>

      <el-dialog v-model="proxyDialogVisible" title="修改代理 DLL" width="420px" align-center>
        <p class="dialog-copy">选择游戏加载 OptiScaler 时使用的代理文件名。通常使用 dxgi.dll；Vulkan、商店版或其他 Loader 可能需要不同名称。修改后在下次安装 / 更新时生效。</p>
        <el-select v-model="proxyDraft" class="proxy-select" placeholder="选择代理 DLL">
          <el-option v-for="proxy in proxyOptions" :key="proxy" :label="proxy" :value="proxy" />
        </el-select>
        <template #footer>
          <el-button @click="proxyDialogVisible = false">取消</el-button>
          <el-button type="primary" @click="saveProxy">保存</el-button>
        </template>
      </el-dialog>
    </div>
  </el-config-provider>
</template>
