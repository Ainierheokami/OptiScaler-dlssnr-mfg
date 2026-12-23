<script setup>
import { computed, h, nextTick, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import appIcon from './assets/app-icon.svg'
import ConfigEditor from './ConfigEditor.vue'
import NetworkSettings from './NetworkSettings.vue'
import BatchUpdate from './BatchUpdate.vue'
import RuntimeLibrary from './RuntimeLibrary.vue'
import SetupDialog from './SetupDialog.vue'
import {
  Box,
  CircleCheckFilled,
  FirstAidKit,
  CopyDocument,
  Delete,
  Document,
  EditPen,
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
  WarningFilled,
  Cpu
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
  managerVersion: '1.3.0',
  elevated: false,
  gpu: null,
  busy: false,
  maximized: false,
  localWorkspaceCoreRoot: null,
  games: [],
  selectedGameId: null,
  selectedGame: null,
  package: null,
  cores: [],
  selectedCoreId: null,
  dlssNrs: [],
  selectedDlssNrId: null,
  activeDlssNr: null,
  scannedDlssNrs: [],
  runtimes: [],
  runtimeCatalog: { revision: 0, unlisted: [] },
  network: { proxyMode: 'system', proxyUrl: '', mirror: '', mirrorPresets: [] },
  latestRelease: null,
  guidance: '先从左侧添加一个游戏。',
  diagnostics: { lastPath: null, lastGame: null },
  logs: [],
  can: {
    installCurrent: false,
    installAll: false,
    setup: false,
    deployDlssNr: false,
    deployRuntime: false,
    restore: false,
    pruneBackups: false,
    proxy: false,
    openFolder: false,
    config: false,
    remove: false,
    uninstall: false,
    diagnose: false
  }
})

const state = reactive(emptyState())
const proxyDialogVisible = ref(false)
const updateDialogVisible = ref(false)
const networkDialogVisible = ref(false)
const configDialogVisible = ref(false)
const gameConfig = ref(null)
const configSaving = ref(false)
const networkTesting = ref(false)
const networkResults = ref([])
const proxyDraft = ref('dxgi.dll')
const bridgeAvailable = ref(false)
const gameQuery = ref('')
const pendingAction = ref('')
const runtimeProgress = ref(null)
const runtimeDownloads = ref([])
const setupDialogVisible = ref(false)
const batchDialogVisible = ref(false)
const setupText = ref(null)
const logView = ref(null)
const logOpen = ref(false)
const diagnosticsOptions = reactive({ eventHours: 24, includeDumps: true, configureLocalDumps: false })
const eventWindowOptions = [
  { value: 1, label: '最近 1 小时' },
  { value: 24, label: '最近 24 小时' },
  { value: 72, label: '最近 3 天' },
  { value: 168, label: '最近 7 天' }
]

function versionNumber(version) {
  const match = /(\d+)\s*$/.exec(version || '')
  return match ? Number(match[1]) : null
}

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
  const core = game.installedVersion || '尚未安装 OptiScaler'
  return game.installedDlssNrVersion ? `${core} · NR ${game.installedDlssNrVersion}` : core
}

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
  if (/完成|已载入|已准备|已添加|已恢复|已卸载|已导入|已切换|已启用|已整理/.test(line)) return 'is-ok'
  return ''
}

const selectedGame = computed(() => state.selectedGame || state.games.find(game => game.id === state.selectedGameId) || null)
const logsText = computed(() => state.logs.join('\n'))
const lastLogLine = computed(() => state.logs.length ? state.logs[state.logs.length - 1] : '')
const selectedRelation = computed(() => versionRelation(selectedGame.value))
const outdatedGameCount = computed(() => state.games.filter(game => versionRelation(game) === 'older').length)
// 日志里的提交号、版本字段是给程序读的，不必显示
const releaseNotes = computed(() => {
  const release = state.latestRelease
  if (!release) return []
  const clean = text => (text || '').split(/\r?\n/)
    .filter(line => !/^- (ManagerVersion|CoreVersion|Commit):/.test(line))
    .join('\n').replace(/\*\*/g, '').replace(/\[([^\]]+)\]\([^)]+\)/g, '$1').replace(/`/g, '').trim()
  return [
    { title: `管理器 v${release.remoteManagerVersion}`, text: clean(release.managerReleaseNotes) },
    { title: `Core ${release.remoteCoreVersion}`, text: clean(release.coreReleaseNotes) }
  ].filter(item => item.text)
})
const proxyPending = computed(() => {
  const game = selectedGame.value
  return Boolean(game?.managedProxyName && game.proxyName && game.managedProxyName.toLowerCase() !== game.proxyName.toLowerCase())
})
const installLabel = computed(() => {
  const relation = selectedRelation.value
  if (!state.package || !selectedGame.value || relation === 'none') return '只装 Core'
  if (relation === 'same') return '重装 Core'
  if (relation === 'newer') return `Core 回退到 ${state.package.version}`
  return '只更新 Core'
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
const installedGameCount = computed(() => state.games.filter(game => game.installedVersion).length)
const backupGameCount = computed(() => state.games.filter(game => game.hasBackup).length)
const onboardingDone = computed(() => state.games.length > 0 && installedGameCount.value > 0)
const filteredGames = computed(() => {
  const query = gameQuery.value.trim().toLocaleLowerCase()
  if (!query) return state.games
  return state.games.filter(game => `${game.name} ${game.path}`.toLocaleLowerCase().includes(query))
})
const activeStepIndex = computed(() => {
  if (!state.games.length) return 1
  if (installedGameCount.value === 0) return 2
  return -1
})
const savedBackupMb = computed(() => {
  const g = selectedGame.value
  if (!g) return 0
  return Math.max(0, Number(((g.backupLogicalMb || 0) - (g.backupPhysicalMb || 0)).toFixed(2)))
})

function send(type, payload = {}) {
  if (!bridgeAvailable.value) {
    ElMessage.info('预览模式：请从 DLSS5Manager.exe 打开此页面。')
    return
  }
  window.chrome.webview.postMessage({ type, ...payload })
}

function run(type, payload = {}) {
  pendingAction.value = type
  send(type, payload)
}

function isRunning(...types) {
  return state.busy && types.includes(pendingAction.value)
}

function handleCoreSelect(coreId) {
  if (!coreId || coreId === state.selectedCoreId) return
  run('switchCore', { coreId })
}

function handleDlssNrSelect(dlssNrId) {
  run('selectDlssNr', { dlssNrId: dlssNrId || '' })
}

async function confirmDeleteCore() {
  if (!state.selectedCoreId || !state.package) return
  try {
    await ElMessageBox.confirm(
      `从管理器核心库中删除“${state.package.displayName}”？不会影响已安装到游戏目录中的文件。`,
      '移除 Core 版本',
      { type: 'warning', confirmButtonText: '移除', cancelButtonText: '取消' }
    )
    run('deleteCore', { coreId: state.selectedCoreId })
  } catch {
    // cancelled
  }
}

async function confirmDeleteDlssNr() {
  if (!state.activeDlssNr) return
  try {
    await ElMessageBox.confirm(
      `从运行库中删除 nvngx_dlssnr.dll v${state.activeDlssNr.fileVersion}？`,
      '移除 DLSS-NR 运行库',
      { type: 'warning', confirmButtonText: '移除', cancelButtonText: '取消' }
    )
    run('deleteDlssNr', { dlssNrId: state.activeDlssNr.id })
  } catch {
    // cancelled
  }
}

function handleRuntimeAction(type, payload) {
  // 下载在后台排队，不占用管理器的其他操作
  if (type === 'runtimeCancel' || type === 'runtimeDownload') send(type, payload)
  else run(type, { ...payload, gameId: selectedGame.value?.id })
}

async function confirmRemoveRuntime(group, version) {
  try {
    await ElMessageBox.confirm(
      `删除已下载的 ${group.name} ${version.version}？已部署到游戏目录中的文件不受影响。`,
      '删除运行库缓存',
      { type: 'warning', confirmButtonText: '删除', cancelButtonText: '取消' }
    )
    run('runtimeDelete', { group: group.group, version: version.version })
  } catch {
    // cancelled
  }
}

async function confirmRuntimePlan(plan) {
  const list = (title, items) => items.length
    ? h('div', { class: 'plan-block' }, [h('strong', title), h('ul', items.map(item => h('li', item)))])
    : null
  try {
    await ElMessageBox.confirm(
      h('div', { class: 'plan' }, [
        h('p', `将 ${plan.name} ${plan.version} 部署到“${plan.gameName}”。原文件会先备份，可用“恢复备份”撤销。`),
        list('写入', plan.write.map(item => item.overwrites ? `${item.path}（覆盖）` : item.path)),
        list('移除旧版文件', plan.remove),
        list('保留不变', plan.keep),
        plan.warnings.length ? h('div', { class: 'plan-block is-warn' }, [h('strong', '注意'), h('ul', plan.warnings.map(item => h('li', item)))]) : null
      ]),
      '部署预览',
      { confirmButtonText: '部署', cancelButtonText: '取消', customClass: 'plan-dialog' }
    )
    run('runtimeDeploy', { gameId: plan.gameId, group: plan.group, version: plan.version })
  } catch {
    // cancelled
  }
}

async function openUpdateDialog() {
  updateDialogVisible.value = true
  if (!state.latestRelease && !state.busy) {
    run('checkUpdates')
  }
}

function testNetwork(draft) {
  networkResults.value = []
  networkTesting.value = bridgeAvailable.value
  send('testNetwork', draft)
}

async function confirmSelfUpdate() {
  if (!state.latestRelease?.hasManagerDownload) return
  try {
    await ElMessageBox.confirm(
      `将下载 DLSS5Manager（${state.latestRelease.remoteManagerVersion || state.latestRelease.tagName}），完成后自动关闭当前窗口并重启升级；你的游戏列表、备份与核心库都会完整保留。`,
      '确认升级 DLSS5Manager',
      { type: 'info', confirmButtonText: '立即更新并重启', cancelButtonText: '取消' }
    )
    run('selfUpdateManager')
  } catch {
    // cancelled
  }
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
  } else if (message.type === 'runtimeProgress') {
    runtimeProgress.value = message.progress
  } else if (message.type === 'setupProgress') {
    setupText.value = message.text
  } else if (message.type === 'config') {
    configSaving.value = false
    gameConfig.value = message.config
    configDialogVisible.value = true
  } else if (message.type === 'configSaved') {
    configSaving.value = false
    configDialogVisible.value = false
  } else if (message.type === 'needAdmin') {
    configSaving.value = false
    confirmElevate(message.gameId, message.gameName)
  } else if (message.type === 'runtimeDownloads') {
    runtimeDownloads.value = message.downloads
  } else if (message.type === 'networkTest') {
    networkTesting.value = false
    networkResults.value = message.results
  } else if (message.type === 'networkSaved') {
    networkDialogVisible.value = false
  } else if (message.type === 'runtimePlan') {
    confirmRuntimePlan(message.plan)
  } else if (message.type === 'toast') {
    configSaving.value = false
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

function saveConfig(changes) {
  configSaving.value = true
  send('saveConfig', { gameId: gameConfig.value.gameId, changes })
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
    // cancelled
  }
}

function startSetup(payload) {
  run('setup', payload)
}

function elevate(gameId) {
  send('restartElevated', { gameId: gameId || selectedGame.value?.id })
}

async function confirmElevate(gameId, gameName) {
  try {
    await ElMessageBox.confirm(
      `“${gameName}”所在的目录只有管理员能写入。以管理员身份重启管理器后再操作一次即可，游戏列表和设置都会保留。`,
      '需要管理员权限',
      { type: 'warning', confirmButtonText: '以管理员身份重启', cancelButtonText: '取消' }
    )
    elevate(gameId)
  } catch {
    // cancelled
  }
}

async function installCoreOnly() {
  const game = selectedGame.value
  if (game.antiCheat && !game.installedVersion) {
    try {
      await ElMessageBox.confirm(
        `检测到反作弊组件 ${game.antiCheat}。在联网游戏里使用可能导致闪退或封号，管理器无法保证安全。`,
        '反作弊风险',
        { type: 'warning', confirmButtonText: '我了解风险，继续', cancelButtonText: '取消' }
      )
    } catch {
      return
    }
  }
  run('installCurrent', { gameId: game.id })
}

async function confirmRestore() {
  if (!selectedGame.value) return
  try {
    await ElMessageBox.confirm(
      `恢复“${selectedGame.value.name}”最近一次安装前的文件？当前 OptiScaler 文件会被移除或覆盖。`,
      '恢复最近一次备份',
      { type: 'warning', confirmButtonText: '恢复', cancelButtonText: '取消' }
    )
    run('restore', { gameId: selectedGame.value.id })
  } catch {
    // cancelled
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
      `卸载“${selectedGame.value.name}”中的 OptiScaler？管理器会移除自己安装的文件，并恢复安装前的原始文件；游戏本体和游戏记录会保留。`,
      '卸载 OptiScaler',
      { type: 'warning', confirmButtonText: '卸载', cancelButtonText: '取消' }
    )
    run('uninstall', { gameId: selectedGame.value.id })
  } catch {
    // cancelled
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
          <span class="ver-pill">v{{ state.managerVersion }}</span>
          <span v-if="state.elevated" class="ver-pill">管理员</span>
        </div>
        <div class="titlebar-status">
          <button
            class="chip chip-button"
            :class="state.latestRelease?.hasManagerUpdate ? 'is-warn' : 'is-muted'"
            type="button"
            title="检查 Core 与管理器版本更新"
            @pointerdown.stop
            @dblclick.stop
            @click.stop="openUpdateDialog"
          >
            <span class="dot" :class="{ 'is-pulse': state.latestRelease?.hasManagerUpdate }"></span>
            {{ state.latestRelease?.hasManagerUpdate ? `发现新版本 v${state.latestRelease.remoteManagerVersion}` : '检查更新' }}
          </button>
          <span v-if="state.busy" class="chip is-warn"><span class="dot is-pulse"></span>正在处理</span>
          <span v-else-if="state.package" class="chip is-ready" :title="state.package.source"><span class="dot"></span>Core {{ state.package.version }}</span>
          <span v-else class="chip is-muted"><span class="dot"></span>未载入 Core</span>
        </div>
        <div class="window-actions">
          <button class="window-action" type="button" aria-label="网络设置" title="网络设置（代理与下载加速）" @pointerdown.stop @dblclick.stop @click.stop="networkDialogVisible = true">
            <el-icon><Setting /></el-icon>
          </button>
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
            <el-icon v-else-if="versionRelation(game) === 'same'" class="game-ok" title="已是当前 Core 版本"><CircleCheckFilled /></el-icon>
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
            <span>第一次使用：先从左侧添加游戏，再点“一键安装”。Core 和适合你显卡的运行库会自动下载并装好。</span>
          </p>

          <!-- 1: Selected game -->
          <section class="card" :class="{ 'is-next': activeStepIndex === 1 }" aria-labelledby="sec-game">
            <header class="card-head">
              <div>
                <h3 id="sec-game"><span class="sec-no">1</span>当前游戏</h3>
                <p>在左侧列表中切换；下面是它现在的安装、DLSS-NR 运行库与去重备份状态。</p>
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
              <dl class="facts is-five">
                <div>
                  <dt>已安装 Core</dt>
                  <dd>{{ selectedGame.installedVersion || '未安装' }}</dd>
                </div>
                <div>
                  <dt>目标 Core</dt>
                  <dd :class="{ 'is-accent': selectedRelation === 'older' || selectedRelation === 'none' }">{{ state.package?.version || '未载入' }}</dd>
                </div>
                <div>
                  <dt>nvngx_dlssnr.dll</dt>
                  <dd :class="{ 'is-accent': !selectedGame.installedDlssNrVersion }">
                    {{ selectedGame.installedDlssNrVersion ? `v${selectedGame.installedDlssNrVersion}` : '未部署' }}
                  </dd>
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

              <div v-if="selectedGame.hasBackup" class="backup-bar">
                <p class="note">
                  <el-icon><InfoFilled /></el-icon>
                  <span>
                    去重备份：已记录 <strong>{{ selectedGame.backupSnapshots }}</strong> 次快照（含配置/原始基线），
                    实体 <strong>{{ selectedGame.backupUniqueBlobs }}</strong> 个，物理占用 <strong>{{ selectedGame.backupPhysicalMb }} MB</strong>
                    <template v-if="savedBackupMb > 0">（SHA-256 去重节省 {{ savedBackupMb }} MB）</template>。
                  </span>
                </p>
                <el-button
                  v-if="state.can.pruneBackups"
                  size="small"
                  text
                  type="primary"
                  :loading="isRunning('pruneBackups')"
                  :disabled="state.busy"
                  @click="run('pruneBackups', { gameId: selectedGame.id })"
                >清理中间快照</el-button>
              </div>

              <div v-if="selectedGame.needsAdmin" class="backup-bar is-warn">
                <p class="note is-warn">
                  <el-icon><WarningFilled /></el-icon>
                  <span>这个游戏目录需要管理员权限才能写入，安装前请先以管理员身份重启管理器。</span>
                </p>
                <el-button size="small" :disabled="state.busy" @click="elevate()">以管理员身份重启</el-button>
              </div>
              <p v-if="selectedGame.antiCheat" class="note is-warn">
                <el-icon><WarningFilled /></el-icon>
                <span>检测到反作弊组件 {{ selectedGame.antiCheat }}，在联网游戏里使用可能导致闪退或封号。</span>
              </p>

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

          <!-- 2: Actions -->
          <section class="card" :class="{ 'is-next': activeStepIndex === 2 }" aria-labelledby="sec-actions">
            <header class="card-head">
              <div>
                <h3 id="sec-actions"><span class="sec-no">2</span>操作</h3>
                <p>{{ state.guidance }}</p>
              </div>
            </header>
            <div class="action-groups">
              <div class="action-group">
                <h4>安装与更新</h4>
                <p>原文件会先备份，已有的 OptiScaler.ini 会保留；若已选定 nvngx_dlssnr.dll 会一并部署。</p>
                <p v-if="setupText" class="setup-progress" aria-live="polite">
                  <span class="dot is-pulse"></span>{{ setupText }}<template v-if="runtimeDownloads.length">，剩余 {{ runtimeDownloads.length }} 个</template>
                  <el-button v-if="runtimeDownloads.length" size="small" text @click="send('runtimeCancel', { all: true })">取消</el-button>
                </p>
                <div class="button-row">
                  <el-button type="primary" class="install-button" :icon="Download" :disabled="!state.can.setup || state.busy" :loading="isRunning('setup')" @click="setupDialogVisible = true">
                    {{ selectedGame?.installedVersion ? '一键更新' : '一键安装' }}
                  </el-button>
                  <el-button v-if="state.games.length > 1" :icon="Refresh" :disabled="!state.can.installAll || state.busy" @click="batchDialogVisible = true">批量更新</el-button>
                  <el-button :icon="Upload" :disabled="!state.can.installCurrent || state.busy" :loading="isRunning('installCurrent')" @click="installCoreOnly">{{ installLabel }}</el-button>
                  <el-button
                    v-if="state.activeDlssNr"
                    :icon="Cpu"
                    :disabled="!state.can.deployDlssNr || state.busy"
                    :loading="isRunning('deployDlssNrOnly')"
                    @click="run('deployDlssNrOnly', { gameId: selectedGame?.id })"
                  >仅更新 NR 运行库</el-button>
                </div>
              </div>
              <div class="action-group">
                <h4>维护</h4>
                <p>不改变已安装的 Core 版本。</p>
                <div class="button-row">
                  <el-button :icon="EditPen" :disabled="!state.can.config || state.busy" @click="send('openConfig', { gameId: selectedGame?.id })">修改配置</el-button>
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

          <!-- 3: Core & DLSS-NR runtime library -->
          <section class="card" :class="{ 'is-next': activeStepIndex === 0 }" aria-labelledby="sec-package">
            <header class="card-head">
              <div>
                <h3 id="sec-package"><span class="sec-no">3</span>Core 核心与运行库</h3>
                <p>统一管理多版本 OptiScaler Core（SHA-256 去重归档）、nvngx_dlssnr.dll 和其他外部运行库。</p>
              </div>
              <span v-if="state.package" class="chip is-ready"><el-icon><CircleCheckFilled /></el-icon>Core 就绪</span>
              <span v-else class="chip is-warn"><el-icon><WarningFilled /></el-icon>尚未载入</span>
            </header>

            <div class="package-row">
              <div class="package-info">
                <span class="package-icon" :class="{ 'is-ready': state.package }"><el-icon><Box /></el-icon></span>
                <div>
                  <strong>
                    {{ state.package ? state.package.displayName : '还没有载入 Core 更新包' }}
                    <span v-if="state.package?.sha256Short" class="mono-tag">#{{ state.package.sha256Short }}</span>
                  </strong>
                  <p class="path" :title="state.package?.source">{{ state.package ? state.package.source : '一键安装时会自动下载，也可以在这里手动导入或下载' }}</p>
                </div>
              </div>
              <div class="button-row">
                <el-button :icon="Document" :loading="isRunning('selectPackage')" :disabled="state.busy" @click="run('selectPackage')">导入 ZIP</el-button>
                <el-button :icon="FolderOpened" :loading="isRunning('selectPackageFolder')" :disabled="state.busy" @click="run('selectPackageFolder')">导入目录</el-button>
                <el-button v-if="state.localWorkspaceCoreRoot" :icon="Cpu" :loading="isRunning('importLocalCore')" :disabled="state.busy" @click="run('importLocalCore')">导入本地编译</el-button>
                <el-button :icon="Download" :loading="isRunning('downloadLatest')" :disabled="state.busy" @click="run('downloadLatest')">下载最新</el-button>
              </div>
            </div>

            <div v-if="state.cores.length" class="library-strip">
              <span class="library-label">托管 Core 版本（{{ state.cores.length }}）</span>
              <el-select
                :model-value="state.selectedCoreId"
                class="library-select"
                placeholder="切换已托管的 Core 版本"
                :disabled="state.busy"
                @change="handleCoreSelect"
              >
                <el-option
                  v-for="core in state.cores"
                  :key="core.id"
                  :label="`${core.version}  (#${core.sha256Short} · ${core.sourceLabel} · ${core.sizeMb} MB)`"
                  :value="core.id"
                />
              </el-select>
              <el-button
                v-if="state.selectedCoreId"
                type="danger"
                text
                size="small"
                :icon="Delete"
                :disabled="state.busy"
                title="从核心库删除此版本"
                @click="confirmDeleteCore"
              >移除</el-button>
            </div>

            <div class="library-strip is-nr">
              <span class="library-label">DLSS-NR 运行库</span>
              <el-select
                :model-value="state.selectedDlssNrId || ''"
                class="library-select"
                placeholder="选择随安装部署的 nvngx_dlssnr.dll"
                :disabled="state.busy"
                @change="handleDlssNrSelect"
              >
                <el-option label="不自动部署（保留游戏目录现有文件）" value="" />
                <el-option
                  v-for="nr in state.dlssNrs"
                  :key="nr.id"
                  :label="`nvngx_dlssnr.dll v${nr.fileVersion}  (#${nr.sha256Short} · ${nr.sourceLabel} · ${nr.sizeMb} MB)`"
                  :value="nr.id"
                />
              </el-select>
              <div class="button-row">
                <el-button size="small" :icon="Upload" :loading="isRunning('importDlssNr')" :disabled="state.busy" @click="run('importDlssNr')">导入 DLL</el-button>
                <el-button size="small" :icon="Search" :loading="isRunning('scanSystemDlssNr')" :disabled="state.busy" @click="run('scanSystemDlssNr')">扫描本机驱动</el-button>
                <el-button
                  v-if="state.activeDlssNr"
                  type="danger"
                  text
                  size="small"
                  :icon="Delete"
                  :disabled="state.busy"
                  title="移除当前选中的 nvngx_dlssnr.dll 版本"
                  @click="confirmDeleteDlssNr"
                >移除</el-button>
              </div>
            </div>

            <div v-if="state.scannedDlssNrs.length" class="scan-box">
              <div class="scan-head">
                <strong>本机发现 {{ state.scannedDlssNrs.length }} 个 nvngx_dlssnr.dll</strong>
                <span>选择即可按 SHA-256 去重导入版本库并启用</span>
              </div>
              <div class="scan-list">
                <div v-for="item in state.scannedDlssNrs" :key="item.sha256Short + item.path" class="scan-item">
                  <div class="scan-copy">
                    <strong>v{{ item.fileVersion }} <span class="mono-tag">#{{ item.sha256Short }}</span> · {{ item.sourceKind }} · {{ item.sizeMb }} MB</strong>
                    <p class="path" :title="item.path">{{ item.path }}</p>
                  </div>
                  <span v-if="item.alreadyImported" class="chip is-ready">已入库</span>
                  <el-button
                    v-else
                    size="small"
                    type="primary"
                    plain
                    :loading="isRunning('importScannedDlssNr')"
                    :disabled="state.busy"
                    @click="run('importScannedDlssNr', { path: item.path, sourceKind: item.sourceKind })"
                  >导入并启用</el-button>
                </div>
              </div>
            </div>

            <RuntimeLibrary
              v-if="state.runtimes.length"
              :groups="state.runtimes"
              :progress="runtimeProgress"
              :downloads="runtimeDownloads"
              :catalog="state.runtimeCatalog"
              :checking="isRunning('checkRuntimes', 'checkUpdates')"
              :busy="state.busy"
              :can-deploy="state.can.deployRuntime"
              :game-name="selectedGame?.name"
              @action="handleRuntimeAction"
              @remove="confirmRemoveRuntime"
            />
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

          <footer class="content-foot">DLSS 5 Manager v{{ state.managerVersion }} · 所有文件与备份仅在本机处理</footer>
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

      <el-dialog v-model="updateDialogVisible" title="检查更新（GitHub Release）" width="520px" align-center>
        <div class="update-panel">
          <div class="update-row">
            <span>当前管理器版本</span>
            <strong>v{{ state.managerVersion }}</strong>
          </div>
          <div class="update-row">
            <span>当前 Core 版本</span>
            <strong>{{ state.package?.version || '未载入' }}</strong>
          </div>

          <template v-if="state.latestRelease">
            <div class="update-divider"></div>
            <div class="update-row">
              <span>远端最新 Release</span>
              <strong>{{ state.latestRelease.tagName }}</strong>
            </div>
            <div class="update-row">
              <span>远端 Core 包</span>
              <strong>{{ state.latestRelease.remoteCoreVersion || '无' }}</strong>
            </div>
            <div class="update-row">
              <span>远端管理器版本</span>
              <strong>
                {{ state.latestRelease.remoteManagerVersion ? `v${state.latestRelease.remoteManagerVersion}` : '未标注' }}
                <span v-if="state.latestRelease.hasManagerUpdate" class="badge is-warn">可升级</span>
              </strong>
            </div>
            <template v-for="notes in releaseNotes" :key="notes.title">
              <h4 class="release-title">{{ notes.title }}</h4>
              <p class="release-notes">{{ notes.text }}</p>
            </template>
          </template>
          <p v-else class="dialog-copy">点击下方“立即检查”向 GitHub 查询最新构建与发布包。</p>
        </div>
        <template #footer>
          <el-button class="dialog-aside" text :icon="Setting" @click="networkDialogVisible = true">网络设置</el-button>
          <el-button :loading="isRunning('checkUpdates')" :disabled="state.busy" @click="run('checkUpdates')">刷新版本</el-button>
          <el-button
            v-if="state.latestRelease?.hasCoreDownload"
            :loading="isRunning('downloadLatest')"
            :disabled="state.busy"
            @click="run('downloadLatest')"
          >下载最新 Core</el-button>
          <el-button
            v-if="state.latestRelease?.hasManagerDownload"
            type="primary"
            :loading="isRunning('selfUpdateManager')"
            :disabled="state.busy"
            @click="confirmSelfUpdate"
          >{{ state.latestRelease.hasManagerUpdate ? '升级并重启' : '重装管理器' }}</el-button>
        </template>
      </el-dialog>

      <SetupDialog
        v-model="setupDialogVisible"
        :game="selectedGame"
        :core-package="state.package"
        :gpu="state.gpu"
        :groups="state.runtimes"
        @start="startSetup"
        @elevate="elevate"
      />
      <BatchUpdate
        v-model="batchDialogVisible"
        :games="state.games"
        :core-package="state.package"
        @start="startSetup"
        @elevate="elevate"
      />
      <ConfigEditor
        v-model="configDialogVisible"
        :config="gameConfig"
        :saving="configSaving"
        @save="saveConfig"
        @elevate="elevate"
      />
      <NetworkSettings
        v-model="networkDialogVisible"
        :network="state.network"
        :testing="networkTesting"
        :results="networkResults"
        @save="draft => send('saveNetwork', draft)"
        @test="testNetwork"
        @reset="networkResults = []"
      />
    </div>
  </el-config-provider>
</template>
