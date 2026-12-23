<script setup>
import { computed, reactive, ref, watch } from 'vue'
import { ElMessageBox } from 'element-plus'
import { InfoFilled, RefreshLeft, Search, WarningFilled } from '@element-plus/icons-vue'
import { bool, commonGroups } from './configCatalog'

const props = defineProps({
  modelValue: Boolean,
  config: { type: Object, default: null },
  saving: Boolean
})
const emit = defineEmits(['update:modelValue', 'save', 'elevate'])

const tab = ref('common')
const query = ref('')
const draft = reactive({})
const openSections = ref([])

const id = item => `${item.section}\n${item.key}`.toLowerCase()
const byId = computed(() => new Map((props.config?.entries ?? []).map(entry => [id(entry), entry])))

watch(() => props.config, (config, previous) => {
  for (const key of Object.keys(draft)) delete draft[key]
  if (config?.gameId === previous?.gameId) return
  tab.value = 'common'
  query.value = ''
  openSections.value = []
})

// 文件里没写的项按“自动”处理，与 Core 一致
const saved = entry => entry.value || 'auto'
const valueOf = entry => draft[id(entry)] ?? saved(entry)
const isChanged = entry => draft[id(entry)] !== undefined

function setValue(entry, value) {
  const next = String(value ?? '').trim() || 'auto'
  if (next === saved(entry)) delete draft[id(entry)]
  else draft[id(entry)] = next
}

// 手写的 0x2d、45、TRUE 等写法也要能对上选项
function normalized(value) {
  const text = String(value).toLowerCase()
  return /^(0x[\da-f]+|-?\d+)$/.test(text) ? String(Number(text)) : text
}

function selected(entry, options) {
  const value = valueOf(entry)
  return options.find(option => normalized(option.value) === normalized(value))?.value ?? value
}

const groups = computed(() => commonGroups
  .map(group => ({ ...group, items: group.items.filter(item => byId.value.has(id(item))).map(item => ({ ...item, entry: byId.value.get(id(item)) })) }))
  .filter(group => group.items.length))

const labels = new Map(commonGroups.flatMap(group => group.items).map(item => [id(item), item.label]))

const sections = computed(() => {
  const words = query.value.trim().toLowerCase()
  const result = new Map()
  for (const entry of props.config?.entries ?? []) {
    const text = `${entry.section} ${entry.key} ${labels.get(id(entry)) ?? ''} ${entry.description}`.toLowerCase()
    if (words && !text.includes(words)) continue
    if (!result.has(entry.section)) result.set(entry.section, [])
    result.get(entry.section).push({ ...entry, isBool: /\btrue or false\b/i.test(entry.description) && /^(auto|true|false)$/i.test(valueOf(entry)) })
  }
  return [...result].map(([name, items]) => ({ name, items, changed: items.filter(isChanged).length, custom: items.filter(item => saved(item) !== 'auto').length }))
})

// 搜索时直接展开结果
const expanded = computed({
  get: () => query.value.trim() ? sections.value.map(section => section.name) : openSections.value,
  set: value => { if (!query.value.trim()) openSections.value = value }
})

const changes = computed(() => Object.entries(draft).map(([key, value]) => {
  const entry = byId.value.get(key)
  return { section: entry.section, key: entry.key, from: entry.value, value }
}))

async function close() {
  if (changes.value.length) {
    try {
      await ElMessageBox.confirm(`有 ${changes.value.length} 项改动还没保存，关闭后会丢失。`, '放弃改动？', {
        type: 'warning', confirmButtonText: '放弃改动', cancelButtonText: '继续编辑'
      })
    } catch {
      return
    }
  }
  emit('update:modelValue', false)
}
</script>

<template>
  <el-dialog
    :model-value="modelValue"
    :title="`修改配置 · ${config?.gameName ?? ''}`"
    width="720px"
    align-center
    class="config-dialog"
    :before-close="close"
  >
    <template v-if="config">
      <p v-if="config.needsAdmin" class="note is-warn">
        <el-icon><WarningFilled /></el-icon>
        <span>
          游戏目录需要管理员权限才能写入，现在只能查看。
          <button class="link-button" type="button" @click="emit('elevate', config.gameId)">以管理员身份重启</button>
        </span>
      </p>
      <p v-if="config.running" class="note is-warn">
        <el-icon><WarningFilled /></el-icon>
        <span>游戏正在运行。改动要重启游戏才生效；期间如果在游戏内菜单里点了保存，会覆盖这里的改动。</span>
      </p>
      <p v-if="!config.hasTemplate" class="note">
        <el-icon><InfoFilled /></el-icon>
        <span>没有找到对应的 Core 包，只能显示配置文件里已有的项。下载 Core 后可以看到全部设置和说明。</span>
      </p>

      <el-tabs v-model="tab" class="config-tabs">
        <el-tab-pane label="常用" name="common">
          <div class="config-scroll">
            <section v-for="group in groups" :key="group.title" class="config-group">
              <h4>{{ group.title }}</h4>
              <div v-for="item in group.items" :key="item.key" class="config-row" :class="{ 'is-changed': isChanged(item.entry) }">
                <div class="config-copy">
                  <strong>{{ item.label }}</strong>
                  <small v-if="item.help">{{ item.help }}</small>
                </div>
                <div class="config-control">
                  <el-select v-if="item.options" :model-value="selected(item.entry, item.options)" :aria-label="item.label" @change="value => setValue(item.entry, value)">
                    <el-option v-for="option in item.options" :key="option.value" :label="option.label" :value="option.value" />
                  </el-select>
                  <el-input-number
                    v-else
                    :model-value="Number.isFinite(Number(valueOf(item.entry))) ? Number(valueOf(item.entry)) : undefined"
                    :min="item.min" :max="item.max" :step="item.step"
                    :placeholder="`自动（${item.automatic}）`"
                    :aria-label="item.label"
                    controls-position="right"
                    @change="value => setValue(item.entry, value)"
                  />
                  <el-button
                    text :icon="RefreshLeft" :disabled="valueOf(item.entry) === 'auto'"
                    :aria-label="`${item.label}恢复自动`" title="恢复自动" @click="setValue(item.entry, 'auto')"
                  />
                </div>
              </div>
            </section>
            <p v-if="!groups.length" class="config-empty">配置文件里没有可识别的常用项，请到“全部设置”中查看。</p>
          </div>
        </el-tab-pane>

        <el-tab-pane label="全部设置" name="all">
          <el-input v-model="query" clearable :prefix-icon="Search" aria-label="搜索配置项" placeholder="搜索名称或说明，例如 log、快捷键" />
          <div class="config-scroll has-search">
            <el-collapse v-model="expanded">
              <el-collapse-item v-for="section in sections" :key="section.name" :name="section.name">
                <template #title>
                  <span class="config-section">{{ section.name }}</span>
                  <span class="count">{{ section.items.length }}</span>
                  <span v-if="section.changed" class="badge is-warn">{{ section.changed }} 项未保存</span>
                  <span v-else-if="section.custom" class="config-custom">{{ section.custom }} 项已设置</span>
                </template>
                <div v-for="entry in section.items" :key="entry.key" class="config-row is-raw" :class="{ 'is-changed': isChanged(entry) }">
                  <div class="config-copy">
                    <strong><code>{{ entry.key }}</code><span v-if="labels.get(id(entry))">{{ labels.get(id(entry)) }}</span></strong>
                    <small v-if="entry.description">{{ entry.description }}</small>
                  </div>
                  <div class="config-control">
                    <el-select v-if="entry.isBool" :model-value="valueOf(entry).toLowerCase()" :aria-label="entry.key" @change="value => setValue(entry, value)">
                      <el-option v-for="option in bool()" :key="option.value" :label="option.label" :value="option.value" />
                    </el-select>
                    <el-input v-else :model-value="valueOf(entry)" :aria-label="entry.key" @update:model-value="value => { draft[id(entry)] = value }" @change="value => setValue(entry, value)" />
                    <el-button
                      text :icon="RefreshLeft" :disabled="valueOf(entry) === 'auto'"
                      :aria-label="`${entry.key} 恢复自动`" title="恢复自动" @click="setValue(entry, 'auto')"
                    />
                  </div>
                </div>
              </el-collapse-item>
            </el-collapse>
            <p v-if="!sections.length" class="config-empty">没有匹配的配置项。</p>
          </div>
        </el-tab-pane>
      </el-tabs>
    </template>

    <template #footer>
      <span class="batch-total">{{ changes.length ? `${changes.length} 项未保存` : '保存后，下次启动游戏时生效' }}</span>
      <el-button @click="close">{{ changes.length ? '取消' : '关闭' }}</el-button>
      <el-button type="primary" :disabled="!changes.length || saving || config?.needsAdmin" :loading="saving" @click="emit('save', changes)">保存</el-button>
    </template>
  </el-dialog>
</template>
