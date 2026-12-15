<script setup>
import { reactive, ref, watch } from 'vue'
import { CircleCheckFilled, InfoFilled, WarningFilled } from '@element-plus/icons-vue'

const props = defineProps({
  modelValue: Boolean,
  network: { type: Object, required: true },
  testing: Boolean,
  results: { type: Array, default: () => [] }
})
const emit = defineEmits(['update:modelValue', 'save', 'test', 'reset'])

const draft = reactive({ proxyMode: 'system', proxyUrl: '', mirror: '' })
const presets = ref([])

watch(() => props.modelValue, open => {
  if (!open) return
  draft.proxyMode = props.network.proxyMode
  draft.proxyUrl = props.network.proxyUrl
  draft.mirror = props.network.mirror
  presets.value = props.network.mirrorPresets
  emit('reset')
})

// 改动后旧的测试结果不再对应当前填写的内容
watch(draft, () => { if (props.results.length) emit('reset') })

function host(url) {
  return url.replace(/^https:\/\//, '').replace(/\/$/, '')
}
</script>

<template>
  <el-dialog :model-value="modelValue" title="网络设置" width="520px" align-center @update:model-value="value => emit('update:modelValue', value)">
    <div class="network-form">
      <section>
        <h4>代理</h4>
        <p>用于检查更新和所有下载。</p>
        <el-radio-group v-model="draft.proxyMode" aria-label="代理方式">
          <el-radio-button value="system">跟随系统</el-radio-button>
          <el-radio-button value="none">不使用</el-radio-button>
          <el-radio-button value="custom">自定义</el-radio-button>
        </el-radio-group>
        <el-input
          v-if="draft.proxyMode === 'custom'"
          v-model="draft.proxyUrl"
          aria-label="代理地址"
          placeholder="http://127.0.0.1:7890 或 socks5://127.0.0.1:1080"
        />
      </section>

      <section>
        <h4>GitHub 下载加速</h4>
        <p>直连下载慢或失败时使用。可以选择，也可以直接输入其他镜像地址。</p>
        <el-select v-model="draft.mirror" filterable allow-create default-first-option aria-label="下载加速">
          <el-option label="不使用" value="" />
          <el-option v-for="preset in presets" :key="preset" :label="host(preset)" :value="preset" />
        </el-select>
        <p class="note">
          <el-icon><InfoFilled /></el-icon>
          <span>镜像是第三方服务，可能随时失效。文件通过 SHA-256 校验后才会使用，失败时自动改回直连。检查更新不走镜像，连不上时请设置代理。</span>
        </p>
      </section>

      <ul v-if="results.length" class="network-results" aria-live="polite">
        <li v-for="item in results" :key="item.name" :class="item.ok ? 'is-ok' : 'is-error'">
          <el-icon><CircleCheckFilled v-if="item.ok" /><WarningFilled v-else /></el-icon>
          <span>{{ item.name }}</span>
          <strong>{{ item.detail }}</strong>
        </li>
      </ul>
    </div>
    <template #footer>
      <el-button class="network-test" :loading="testing" @click="emit('test', { ...draft })">测试连接</el-button>
      <el-button @click="emit('update:modelValue', false)">取消</el-button>
      <el-button type="primary" @click="emit('save', { ...draft })">保存</el-button>
    </template>
  </el-dialog>
</template>
