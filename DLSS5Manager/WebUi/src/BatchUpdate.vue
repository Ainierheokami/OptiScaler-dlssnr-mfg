<script setup>
import { computed, ref, watch } from 'vue'
import { WarningFilled } from '@element-plus/icons-vue'

const props = defineProps({
  modelValue: Boolean,
  games: { type: Array, required: true },
  corePackage: { type: Object, default: null }
})
const emit = defineEmits(['update:modelValue', 'start', 'elevate'])

const picked = ref([])
const runtimeMode = ref('installed')
const accepted = ref(false)

watch(() => props.modelValue, open => {
  if (!open) return
  accepted.value = false
  runtimeMode.value = 'installed'
  // 没装过的游戏不默认勾选，避免误装
  picked.value = props.games.filter(game => game.exists && game.installedVersion).map(game => game.id)
})

const chosen = computed(() => props.games.filter(game => picked.value.includes(game.id)))
const adminGame = computed(() => chosen.value.find(game => game.needsAdmin))
// 已经装过的游戏之前确认过风险，只对新装的再次提醒
const riskyGames = computed(() => chosen.value.filter(game => game.antiCheat && !game.installedVersion))

function coreText(game) {
  if (!game.exists) return '游戏目录不存在'
  const target = props.corePackage?.version ?? '最新版'
  if (!game.installedVersion) return `未安装 → ${target}`
  return game.installedVersion === target ? `${target} · 已是当前版本` : `${game.installedVersion} → ${target}`
}

function start() {
  emit('start', { games: chosen.value.map(game => game.id), runtimeMode: runtimeMode.value })
  emit('update:modelValue', false)
}
</script>

<template>
  <el-dialog :model-value="modelValue" title="批量更新" width="560px" align-center @update:model-value="value => emit('update:modelValue', value)">
    <p class="dialog-copy">需要的文件会先全部下载好，再依次更新所选游戏。某个游戏失败会自动还原，不影响其他游戏。</p>

    <el-checkbox-group v-model="picked" class="setup-list">
      <el-checkbox v-for="game in games" :key="game.id" :value="game.id" :disabled="!game.exists" class="setup-row">
        <span class="setup-copy">
          <strong>
            {{ game.name }}
            <span v-if="game.needsAdmin" class="badge is-warn">需管理员</span>
            <span v-if="game.antiCheat" class="badge is-warn">反作弊</span>
          </strong>
          <small>Core {{ coreText(game) }}</small>
        </span>
      </el-checkbox>
    </el-checkbox-group>

    <h4 class="batch-title">运行库</h4>
    <el-radio-group v-model="runtimeMode" class="batch-modes">
      <el-radio value="installed">更新已装的<small>只把游戏里已有的升级到最新版</small></el-radio>
      <el-radio value="recommended">更新并补齐推荐的<small>缺少的也按你的显卡装上</small></el-radio>
      <el-radio value="none">不动运行库<small>只更新 Core</small></el-radio>
    </el-radio-group>

    <div v-if="riskyGames.length" class="risk">
      <p class="note is-warn">
        <el-icon><WarningFilled /></el-icon>
        <span>{{ riskyGames.map(game => game.name).join('、') }} 带有反作弊组件，使用后可能闪退或封号。</span>
      </p>
      <el-checkbox v-model="accepted">我了解风险，仍要安装</el-checkbox>
    </div>
    <p v-if="adminGame" class="note is-warn">
      <el-icon><WarningFilled /></el-icon>
      <span>“{{ adminGame.name }}”的目录需要管理员权限。请先以管理员身份重启，或取消勾选它。</span>
    </p>

    <template #footer>
      <span class="batch-total">已选 {{ chosen.length }} 个游戏</span>
      <el-button @click="emit('update:modelValue', false)">取消</el-button>
      <el-button v-if="adminGame" type="primary" @click="emit('elevate', adminGame.id)">以管理员身份重启</el-button>
      <el-button v-else type="primary" :disabled="!chosen.length || (riskyGames.length > 0 && !accepted)" @click="start">开始更新</el-button>
    </template>
  </el-dialog>
</template>
