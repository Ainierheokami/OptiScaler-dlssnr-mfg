<script setup>
import { computed, onMounted, onUnmounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  ArrowRight,
  Box,
  CircleCheckFilled,
  Collection,
  CopyDocument,
  Delete,
  Download,
  FolderOpened,
  InfoFilled,
  Close,
  FullScreen,
  Minus,
  Plus,
  Refresh,
  RefreshLeft,
  Search,
  Setting,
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
  games: [],
  selectedGameId: null,
  selectedGame: null,
  package: null,
  guidance: '先选择一个 OptiScaler 更新包，再添加游戏。',
  logs: [],
  can: {
    installCurrent: false,
    installAll: false,
    restore: false,
    proxy: false,
    openFolder: false,
    remove: false,
    uninstall: false
  }
})

const state = reactive(emptyState())
const proxyDialogVisible = ref(false)
const proxyDraft = ref('dxgi.dll')
const bridgeAvailable = ref(false)
const gameQuery = ref('')

const selectedGame = computed(() => state.selectedGame || state.games.find(game => game.id === state.selectedGameId) || null)
const logsText = computed(() => state.logs.join('\n'))
const packageReady = computed(() => Boolean(state.package))
const filteredGames = computed(() => {
  const query = gameQuery.value.trim().toLocaleLowerCase()
  if (!query) return state.games
  return state.games.filter(game => `${game.name} ${game.path}`.toLocaleLowerCase().includes(query))
})
const installedGameCount = computed(() => state.games.filter(game => game.installedVersion).length)
const backupGameCount = computed(() => state.games.filter(game => game.hasBackup).length)
const activeStepIndex = computed(() => {
  if (!packageReady.value) return 0
  if (!selectedGame.value) return 1
  if (!state.can.installCurrent && !state.can.installAll) return 2
  return 2
})
const steps = computed(() => [
  { number: '01', title: '选择更新包', description: '准备要安装的版本', done: packageReady.value },
  { number: '02', title: '添加游戏', description: '选择实际加载的 EXE', done: Boolean(selectedGame.value) },
  { number: '03', title: '安装或更新', description: '备份后复制文件', done: Boolean(selectedGame.value?.installedVersion) }
])

function send(type, payload = {}) {
  if (!bridgeAvailable.value) {
    ElMessage.info('预览模式：请从 DLSS5Manager.exe 打开此页面。')
    return
  }
  window.chrome.webview.postMessage({ type, ...payload })
}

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
  send('setProxy', { gameId: selectedGame.value.id, proxyName: proxyDraft.value })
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
    send('installAll')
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
    send('restore', { gameId: selectedGame.value.id })
  } catch {
    // User cancelled the confirmation.
  }
}

async function confirmUninstall() {
  if (!selectedGame.value || !state.can.uninstall) return
  try {
    await ElMessageBox.confirm(
      `卸载“${selectedGame.value.name}”中的 OptiScaler？管理器会移除自己安装的文件，并尽量恢复安装前的文件；游戏本体和游戏记录会保留。`,
      '卸载 OptiScaler',
      { type: 'warning', confirmButtonText: '卸载', cancelButtonText: '取消' }
    )
    send('uninstall', { gameId: selectedGame.value.id })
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
      <header class="window-chrome" @pointerdown="beginWindowDrag" @dblclick="toggleWindowSize">
        <div class="window-title">
          <span class="window-title-mark"><el-icon><Box /></el-icon></span>
          <strong>DLSS 5 Manager</strong>
          <span>OptiScaler 多游戏管理器</span>
        </div>
        <div class="window-actions">
          <button class="window-action" type="button" aria-label="最小化" title="最小化" @pointerdown.stop @click.stop="windowAction('minimize')">
            <el-icon><Minus /></el-icon>
          </button>
          <button class="window-action" type="button" aria-label="最大化" title="最大化 / 还原" @pointerdown.stop @click.stop="toggleWindowSize">
            <el-icon><FullScreen /></el-icon>
          </button>
          <button class="window-action is-close" type="button" aria-label="关闭" title="关闭" @pointerdown.stop @click.stop="windowAction('close')">
            <el-icon><Close /></el-icon>
          </button>
        </div>
      </header>

      <aside class="sidebar">
        <div class="brand-lockup">
          <div class="brand-mark"><el-icon><Box /></el-icon></div>
          <div>
            <span class="brand-eyebrow">OPTISCALER TOOLKIT</span>
            <h1>DLSS 5 Manager</h1>
          </div>
        </div>

        <div class="sidebar-heading">
          <div>
            <span class="eyebrow">GAME LIBRARY</span>
            <h2>我的游戏</h2>
          </div>
          <div class="sidebar-heading-actions">
            <el-tag round effect="dark" class="count-tag">{{ state.games.length }}</el-tag>
            <el-button type="primary" size="small" class="add-game-inline" :loading="state.busy" :disabled="state.busy" @click="send('addGame')">
              <el-icon><Plus /></el-icon>
              添加游戏
            </el-button>
          </div>
        </div>

        <el-input
          v-if="state.games.length"
          v-model="gameQuery"
          class="game-search"
          clearable
          size="small"
          aria-label="搜索游戏"
          placeholder="搜索游戏或安装路径"
        >
          <template #prefix><el-icon><Search /></el-icon></template>
        </el-input>

        <div class="game-list" :class="{ 'is-empty': !state.games.length || !filteredGames.length }">
          <button
            v-for="game in filteredGames"
            :key="game.id"
            class="game-item"
            :class="{ 'is-selected': game.id === state.selectedGameId }"
            type="button"
            @click="chooseGame(game.id)"
          >
            <span class="game-icon"><el-icon><FolderOpened /></el-icon></span>
            <span class="game-copy">
              <strong>{{ game.name }}</strong>
              <small>{{ game.installedVersion || '尚未安装 OptiScaler' }}</small>
            </span>
            <span v-if="game.hasBackup" class="game-backup-dot" title="已有可恢复备份"></span>
            <el-icon v-if="game.id === state.selectedGameId" class="game-arrow"><ArrowRight /></el-icon>
          </button>
          <el-empty v-if="!state.games.length" :image-size="58" description="还没有添加游戏" />
          <div v-else-if="!filteredGames.length" class="filtered-empty">
            <el-icon><Search /></el-icon>
            <strong>没有找到匹配的游戏</strong>
            <span>尝试搜索名称或安装路径</span>
          </div>
        </div>

        <div class="sidebar-footer">
          <p class="sidebar-tip"><el-icon><InfoFilled /></el-icon> 选择游戏后可安装、更新、卸载或恢复备份</p>
        </div>
      </aside>

      <main class="content-area">
        <header class="topbar">
          <div class="breadcrumb">
            <span>管理中心</span>
            <el-icon><ArrowRight /></el-icon>
            <strong>游戏与更新</strong>
          </div>
          <div class="topbar-meta">
            <span class="local-badge"><span class="status-dot"></span>本机安全处理</span>
            <el-tag v-if="state.package" type="success" effect="dark" round>
              <el-icon><CircleCheckFilled /></el-icon> {{ state.package.version }} · Windows x64
            </el-tag>
            <el-tag v-else type="info" effect="plain" round>等待选择更新包</el-tag>
          </div>
        </header>

        <section class="welcome-row">
          <div class="welcome-copy">
            <span class="eyebrow">A QUIET WAY TO UPDATE GAMES</span>
            <h2>把 OptiScaler 更新<br /><em>变成清晰的三步</em></h2>
            <p>统一管理多个游戏的安装、更新和回滚，每次操作都会留下可恢复的备份。</p>
          </div>
          <div class="welcome-rail">
            <div class="step-track">
              <div v-for="(step, index) in steps" :key="step.number" class="step-item" :class="{ 'is-done': step.done, 'is-active': index === activeStepIndex && !step.done }">
                <span class="step-number">{{ step.number }}</span>
                <div>
                  <strong>{{ step.title }}</strong>
                  <small>{{ step.description }}</small>
                </div>
              </div>
            </div>
            <div class="metric-strip">
              <div class="metric-item"><span>已管理游戏</span><strong>{{ state.games.length }}</strong></div>
              <div class="metric-item"><span>已安装</span><strong>{{ installedGameCount }}</strong></div>
              <div class="metric-item"><span>可恢复备份</span><strong>{{ backupGameCount }}</strong></div>
            </div>
          </div>
        </section>

        <section class="overview-grid">
          <el-card class="surface-card package-card" shadow="never">
            <div class="card-heading">
              <div>
                <span class="card-kicker">STEP 01 · PACKAGE</span>
                <h3>更新包</h3>
                <p>所有游戏都会使用这里选中的版本。</p>
              </div>
              <el-icon class="heading-icon"><Collection /></el-icon>
            </div>
            <div v-if="state.package" class="package-detail">
              <div class="version-line">
                <span class="version-dot"></span>
                <strong>{{ state.package.displayName }}</strong>
                <el-tag size="small" type="success" effect="plain">已准备</el-tag>
              </div>
              <p class="path-line" :title="state.package.source">{{ state.package.source }}</p>
            </div>
            <div v-else class="inline-empty">
              <el-icon><WarningFilled /></el-icon>
              <span>选择本地 ZIP / 目录，或下载最新 Release</span>
            </div>
            <div class="card-actions">
              <el-button type="primary" :loading="state.busy" @click="send('selectPackage')">
                <el-icon><FolderOpened /></el-icon>
                选择本地包
              </el-button>
              <el-button plain :loading="state.busy" @click="send('downloadLatest')">
                <el-icon><Download /></el-icon>
                下载最新 Release
              </el-button>
            </div>
          </el-card>

          <el-card class="surface-card current-card" shadow="never">
            <div class="card-heading">
              <div>
                <span class="card-kicker">STEP 02 · GAME</span>
                <h3>当前游戏</h3>
                <p>选择一个游戏查看安装状态。</p>
              </div>
              <el-icon class="heading-icon"><FolderOpened /></el-icon>
            </div>
            <template v-if="selectedGame">
              <div class="current-game-name">{{ selectedGame.name }}</div>
              <div class="path-line" :title="selectedGame.path">{{ selectedGame.path }}</div>
              <div class="detail-pills">
                <div class="detail-pill"><span>已安装版本</span><strong>{{ selectedGame.installedVersion || '未安装' }}</strong></div>
                <div class="detail-pill"><span>当前注入 DLL</span><strong>{{ selectedGame.managedProxyName || '尚未注入' }}</strong></div>
                <div class="detail-pill status-pill" :class="selectedGame.installedVersion ? 'is-ready' : 'is-muted'">
                  <el-icon v-if="selectedGame.installedVersion"><CircleCheckFilled /></el-icon>
                  <el-icon v-else><InfoFilled /></el-icon>
                  {{ selectedGame.installedVersion ? '已安装' : '等待安装' }}
                </div>
              </div>
            </template>
            <div v-else class="current-empty">
              <div class="empty-orb"><el-icon><FolderOpened /></el-icon></div>
              <div><strong>还没有选择游戏</strong><p>从左侧添加游戏后，在这里查看安装状态。</p></div>
            </div>
            <div class="card-actions compact-actions">
              <el-button plain :disabled="!state.can.proxy || state.busy" @click="openProxyDialog">
                <el-icon><Setting /></el-icon>
                修改代理 DLL
              </el-button>
              <el-button plain :disabled="!state.can.openFolder || state.busy" @click="send('openFolder', { gameId: selectedGame?.id })">
                <el-icon><FolderOpened /></el-icon>
                打开游戏目录
              </el-button>
            </div>
          </el-card>
        </section>

        <el-card class="surface-card action-card" shadow="never">
          <div class="action-heading">
            <div>
              <span class="card-kicker">STEP 03 · ACTIONS</span>
              <h3>开始操作</h3>
              <p>管理器会先备份被替换的文件，已有 OptiScaler.ini 会保留。</p>
            </div>
            <el-tag v-if="state.busy" type="warning" effect="dark" round>正在处理</el-tag>
            <el-tag v-else-if="state.can.installCurrent || state.can.installAll" type="success" effect="plain" round>可以开始</el-tag>
            <el-tag v-else type="info" effect="plain" round>等待前置步骤</el-tag>
          </div>
          <div class="action-grid">
            <div class="primary-action">
              <el-button type="primary" size="large" class="install-button" :disabled="!state.can.installCurrent || state.busy" :loading="state.busy" @click="send('installCurrent', { gameId: selectedGame?.id })">
                <el-icon><Upload /></el-icon>
                安装 / 更新当前游戏
              </el-button>
              <span>自动创建备份，出现问题时可以恢复。</span>
            </div>
            <div class="secondary-actions">
              <el-button :disabled="!state.can.installAll || state.busy" @click="confirmInstallAll">
                <el-icon><Refresh /></el-icon>
                批量更新所有游戏
              </el-button>
              <el-button :disabled="!state.can.restore || state.busy" @click="confirmRestore">
                <el-icon><RefreshLeft /></el-icon>
                恢复最近一次备份
              </el-button>
              <el-button type="warning" plain :disabled="!state.can.uninstall || state.busy" @click="confirmUninstall">
                <el-icon><Delete /></el-icon>
                卸载 OptiScaler
              </el-button>
              <el-button type="danger" plain :disabled="!state.can.remove || state.busy" @click="confirmRemove">
                <el-icon><Delete /></el-icon>
                移除当前记录
              </el-button>
            </div>
          </div>
          <div class="guidance-line"><el-icon><InfoFilled /></el-icon> {{ state.guidance }}</div>
        </el-card>

        <el-card class="surface-card log-card" shadow="never">
          <div class="log-heading">
            <div>
              <span class="card-kicker">ACTIVITY LOG</span>
              <h3>最近操作</h3>
            </div>
            <el-button text @click="send('clearLog')"><el-icon><CopyDocument /></el-icon> 清空</el-button>
          </div>
          <el-input :model-value="logsText" type="textarea" readonly resize="none" class="log-input" placeholder="完成操作后，详细日志会显示在这里。" />
        </el-card>

        <footer class="content-footer">
          <span><span class="footer-dot"></span> OptiScaler 多游戏管理器</span>
          <span>文件只在本机处理 · 备份可恢复</span>
        </footer>
      </main>

      <el-dialog v-model="proxyDialogVisible" title="修改代理 DLL" width="420px" align-center>
        <p class="dialog-copy">选择游戏加载 OptiScaler 时使用的代理文件名。通常使用 dxgi.dll；Vulkan、商店版或其他 Loader 可能需要不同名称。</p>
        <el-select v-model="proxyDraft" class="proxy-select" placeholder="选择代理 DLL">
          <el-option v-for="proxy in proxyOptions" :key="proxy" :label="proxy" :value="proxy" />
        </el-select>
        <template #footer>
          <el-button @click="proxyDialogVisible = false">取消</el-button>
          <el-button type="primary" @click="saveProxy">保存设置</el-button>
        </template>
      </el-dialog>
    </div>
  </el-config-provider>
</template>
