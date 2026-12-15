<script setup>
import { computed, reactive, ref, watch } from 'vue'
import { InfoFilled, WarningFilled } from '@element-plus/icons-vue'

const props = defineProps({
  modelValue: Boolean,
  game: { type: Object, default: null },
  corePackage: { type: Object, default: null },
  gpu: { type: Object, default: null },
  groups: { type: Array, required: true }
})
const emit = defineEmits(['update:modelValue', 'start', 'elevate'])

const picked = ref([])
const accepted = ref(false)

// 每组取清单里最新的版本，推荐的排在前面
const rows = computed(() => props.groups
  .filter(group => group.plain)
  .map(group => {
    const latest = group.versions[0]
    const installed = group.installed?.state === 'installed' ? group.installed.version : null
    return {
      group: group.group,
      name: group.name,
      purpose: group.purpose,
      recommended: group.recommended,
      version: latest.version,
      sizeMb: latest.sizeMb,
      cached: latest.cache === 'ready',
      current: installed === latest.version,
      from: installed && installed !== latest.version ? installed : null,
      // 来源不明的文件可能是用户自己放的，默认不覆盖
      custom: group.installed?.state === 'unknown'
    }
  })
  .sort((a, b) => Number(b.recommended) - Number(a.recommended)))

watch(() => props.modelValue, open => {
  if (!open) return
  accepted.value = false
  picked.value = rows.value.filter(row => row.recommended && !row.current && !row.custom).map(row => row.group)
})

const chosen = computed(() => rows.value.filter(row => picked.value.includes(row.group)))
const downloadMb = computed(() => chosen.value.filter(row => !row.cached).reduce((sum, row) => sum + row.sizeMb, 0))

function stateText(row) {
  if (row.current) return '已是最新'
  if (row.custom) return '已有其他版本'
  if (row.from) return `${row.from} → ${row.version}`
  return row.cached ? `${row.version} · 已下载` : `${row.version} · ${row.sizeMb} MB`
}

function start() {
  emit('start', { games: [props.game.id], items: chosen.value.map(({ group, version }) => ({ group, version })) })
  emit('update:modelValue', false)
}
</script>

<template>
  <el-dialog :model-value="modelValue" title="一键安装" width="560px" align-center @update:model-value="value => emit('update:modelValue', value)">
    <p class="dialog-copy">
      安装到“{{ game?.name }}”。
      {{ gpu ? `已按你的显卡 ${gpu.name} 勾好推荐项，` : '没有识别到显卡，已勾选通用推荐项，' }}不确定就直接开始安装。
    </p>

    <div class="setup-list">
      <div class="setup-row is-core">
        <span class="setup-copy"><strong>OptiScaler Core</strong><small>必装，游戏内菜单和所有功能都由它提供</small></span>
        <span class="setup-state">{{ corePackage ? corePackage.version : '自动下载最新版' }}</span>
      </div>
      <el-checkbox-group v-model="picked">
        <el-checkbox v-for="row in rows" :key="row.group" :value="row.group" class="setup-row">
          <span class="setup-copy">
            <strong>{{ row.name }}<span v-if="row.recommended" class="badge is-accent">推荐</span></strong>
            <small>{{ row.purpose }}</small>
          </span>
          <span class="setup-state">{{ stateText(row) }}</span>
        </el-checkbox>
      </el-checkbox-group>
    </div>

    <p class="note">
      <el-icon><InfoFilled /></el-icon>
      <span>原文件会先备份，可用“恢复备份”一次撤销。SM86 和 MFG-Unlocker 需要另外开启，请在“其他运行库”里单独部署。</span>
    </p>
    <div v-if="game?.antiCheat" class="risk">
      <p class="note is-warn">
        <el-icon><WarningFilled /></el-icon>
        <span>检测到反作弊组件 {{ game.antiCheat }}。在联网游戏里使用可能导致闪退或封号，管理器无法保证安全。</span>
      </p>
      <el-checkbox v-model="accepted">我了解风险，仍要安装</el-checkbox>
    </div>
    <p v-if="game?.needsAdmin" class="note is-warn">
      <el-icon><WarningFilled /></el-icon>
      <span>这个游戏目录需要管理员权限才能写入。请先以管理员身份重启管理器，再点一次一键安装。</span>
    </p>

    <template #footer>
      <span class="batch-total">{{ downloadMb ? `需下载 ${downloadMb.toFixed(1)} MB` : corePackage ? '无需下载' : '需下载 Core' }}</span>
      <el-button @click="emit('update:modelValue', false)">取消</el-button>
      <el-button v-if="game?.needsAdmin" type="primary" @click="emit('elevate', game.id)">以管理员身份重启</el-button>
      <el-button v-else type="primary" :disabled="Boolean(game?.antiCheat) && !accepted" @click="start">开始安装</el-button>
    </template>
  </el-dialog>
</template>
