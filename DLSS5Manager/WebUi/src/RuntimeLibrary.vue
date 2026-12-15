<script setup>
import { computed, reactive, ref } from 'vue'
import RuntimeBatch from './RuntimeBatch.vue'
import { Refresh, ArrowDown, CircleCheck, Close, Delete, Download, InfoFilled, Upload } from '@element-plus/icons-vue'

const props = defineProps({
  groups: { type: Array, required: true },
  progress: { type: Object, default: null },
  downloads: { type: Array, default: () => [] },
  catalog: { type: Object, required: true },
  checking: Boolean,
  busy: Boolean,
  canDeploy: Boolean,
  gameName: { type: String, default: '' }
})
const emit = defineEmits(['action', 'remove'])

const open = ref(false)
const batchOpen = ref(false)
const chosen = reactive({})

const coreGroups = computed(() => props.groups.filter(group => !group.standalone))
const standaloneGroups = computed(() => props.groups.filter(group => group.standalone))
const versionCount = computed(() => props.groups.reduce((sum, group) => sum + group.versions.length, 0))
const readyCount = computed(() => props.groups.reduce(
  (sum, group) => sum + group.versions.filter(version => version.cache === 'ready').length, 0))

// 默认选中游戏里正在用的版本，否则选清单中的第一个（最新）
function current(group) {
  const version = chosen[group.group] || group.installed?.version
  return group.versions.find(item => item.version === version) || group.versions[0]
}

function cacheChip(version) {
  if (version.cache === 'ready') return { tone: 'is-ready', text: '已下载' }
  if (version.cache === 'broken') return { tone: 'is-danger', text: '缓存损坏' }
  return { tone: 'is-muted', text: '未下载' }
}

function installedText(group) {
  const installed = group.installed
  if (!installed) return '—'
  switch (installed.state) {
    case 'installed': return installed.version
    case 'mixed': return '版本不一致'
    case 'unknown': return installed.version ? `其他版本 ${installed.version}` : '其他版本'
    default: return '无'
  }
}

// 当前游戏里装的是清单内的旧版本
function outdated(group) {
  const installed = group.installed
  return installed?.state === 'installed' && installed.version !== group.versions[0].version
}

const outdatedCount = computed(() => props.groups.filter(outdated).length)
const catalogDate = computed(() => {
  const text = String(props.catalog.revision)
  return text.length >= 8 ? `${text.slice(0, 4)}-${text.slice(4, 6)}-${text.slice(6, 8)}` : '内置'
})

function isInstalled(group) {
  return group.installed?.state === 'installed' && group.installed.version === current(group).version
}

function downloadOf(group, version) {
  return props.downloads.find(item => item.group === group.group && item.version === version.version)
}

function progressFor(group) {
  const version = current(group)
  const download = downloadOf(group, version)
  if (download) return { ...download, cancel: { group: download.group, version: download.version } }
  const progress = props.progress
  return progress?.group === group.group && progress.version === version.version ? { ...progress, cancel: {} } : null
}

const batchItems = computed(() => props.groups
  .map(group => ({ group, version: current(group) }))
  .filter(({ group, version }) => version.cache !== 'ready' && !downloadOf(group, version))
  .map(({ group, version }) => ({
    group: group.group,
    name: group.name,
    version: version.version,
    sizeMb: version.sizeMb,
    purpose: group.purpose,
    recommended: group.recommended
  })))
const queueText = computed(() => {
  const running = props.downloads.filter(item => item.running).length
  const waiting = props.downloads.length - running
  return waiting ? `正在下载 ${running} 个，排队 ${waiting} 个` : `正在下载 ${running} 个`
})

function download(items) {
  emit('action', 'runtimeDownload', { items })
}

function act(type, group) {
  emit('action', type, { group: group.group, version: current(group).version })
}
</script>

<template>
  <div class="runtime-box">
    <button class="runtime-toggle" :class="{ 'is-open': open }" type="button" :aria-expanded="open" aria-controls="runtime-list" @click="open = !open">
      <el-icon class="log-caret"><ArrowDown /></el-icon>
      <strong>其他运行库</strong>
      <span>Streamline、DLSS、XeSS、FidelityFX、SM86、MFG-Unlocker</span>
      <span v-if="downloads.length" class="count is-active">{{ queueText }}</span>
      <span v-else class="count">已下载 {{ readyCount }} / {{ versionCount }}</span>
    </button>

    <div v-show="open" id="runtime-list" class="runtime-list">
      <p class="note">
        <el-icon><InfoFilled /></el-icon>
        <span>从 GitHub 上的原提供方下载（可在右上角的网络设置中开启加速），按内置清单核对大小和 SHA-256。不清楚要哪些就用上方“操作”里的一键安装，标有“推荐”的适合你的显卡。“部署”只写入当前游戏{{ gameName ? `“${gameName}”` : '' }}，会先给出预览。</span>
      </p>

      <div class="runtime-tools">
        <span>{{ downloads.length ? queueText : `清单版本 ${catalogDate}${outdatedCount ? `，当前游戏有 ${outdatedCount} 个可更新` : ''}` }}</span>
        <el-button v-if="downloads.length" size="small" text :icon="Close" @click="emit('action', 'runtimeCancel', { all: true })">全部取消</el-button>
        <el-button size="small" :icon="Refresh" :loading="checking" :disabled="busy" @click="emit('action', 'checkRuntimes', {})">检查更新</el-button>
        <el-button size="small" :icon="Download" :disabled="!batchItems.length" @click="batchOpen = true">批量下载</el-button>
      </div>

      <p v-if="catalog.unlisted.length" class="note">
        <el-icon><InfoFilled /></el-icon>
        <span>上游已有新版本，确认兼容后会收录：{{ catalog.unlisted.join('、') }}。</span>
      </p>

      <template v-for="section in [coreGroups, standaloneGroups]" :key="section === coreGroups ? 'core' : 'standalone'">
        <div v-if="section.length && section[0].standalone" class="runtime-section">
          <h4>独立代理</h4>
          <p>自带 version.dll，不经过 OptiScaler Core，也不能和 Core 装在同一个游戏里。仅限 DX12 与 RTX 20 / 30。</p>
        </div>
        <div v-for="group in section" :key="group.group" class="runtime-row">
          <div class="runtime-name">
            <strong>{{ group.name }}<span v-if="group.recommended" class="badge is-accent" title="适合你的显卡">推荐</span></strong>
            <small>{{ group.purpose }}</small>
            <small :class="{ 'is-warn': group.installed?.state === 'mixed' }">当前游戏：{{ installedText(group) }}<template v-if="outdated(group)">，<em>可更新到 {{ group.versions[0].version }}</em></template></small>
          </div>
          <el-select
            :model-value="current(group).version"
            class="runtime-select"
            :aria-label="`${group.name} 版本`"
            :disabled="busy"
            @change="value => { chosen[group.group] = value }"
          >
            <el-option
              v-for="version in group.versions"
              :key="version.version"
              :value="version.version"
              :label="`${version.version} · ${version.sizeMb} MB`"
            />
          </el-select>

          <div v-if="progressFor(group)" class="runtime-progress">
            <span>{{ progressFor(group).stage }}</span>
            <el-progress :percentage="progressFor(group).percent" :stroke-width="6" />
            <el-button size="small" text :icon="Close" @click="emit('action', 'runtimeCancel', progressFor(group).cancel)">取消</el-button>
          </div>
          <template v-else>
            <span
              class="chip"
              :class="cacheChip(current(group)).tone"
              :title="current(group).sources.map(source => `${source.url}\nSHA-256 ${source.sha256}`).join('\n\n')"
            >{{ cacheChip(current(group)).text }}</span>
            <div class="button-row">
              <template v-if="current(group).cache === 'ready'">
                <el-button size="small" type="primary" plain :disabled="busy || !canDeploy" @click="act('runtimePlan', group)">
                  {{ isInstalled(group) ? '重新部署' : '部署' }}
                </el-button>
                <el-button size="small" text :icon="CircleCheck" title="重新核对缓存文件" aria-label="校验" :disabled="busy" @click="act('runtimeVerify', group)" />
                <el-button size="small" text type="danger" :icon="Delete" title="删除缓存" aria-label="删除缓存" :disabled="busy" @click="emit('remove', group, current(group))" />
              </template>
              <template v-else>
                <el-button size="small" :icon="Download" @click="download([{ group: group.group, version: current(group).version }])">下载</el-button>
                <el-button size="small" text :icon="Upload" title="导入已下载的原始文件" :disabled="busy" @click="act('runtimeImport', group)">导入</el-button>
              </template>
            </div>
          </template>
        </div>
      </template>
    </div>
    <RuntimeBatch v-model="batchOpen" :items="batchItems" @download="download" />
  </div>
</template>
