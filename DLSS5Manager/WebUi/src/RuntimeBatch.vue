<script setup>
import { computed, ref, watch } from 'vue'

const props = defineProps({
  modelValue: Boolean,
  // [{ group, name, purpose, version, sizeMb, recommended }]，只含尚未下载的版本
  items: { type: Array, required: true }
})
const emit = defineEmits(['update:modelValue', 'download'])

const picked = ref([])

watch(() => props.modelValue, open => {
  if (open) picked.value = props.items.filter(item => item.recommended).map(item => item.group)
})

const chosen = computed(() => props.items.filter(item => picked.value.includes(item.group)))
const totalMb = computed(() => chosen.value.reduce((sum, item) => sum + item.sizeMb, 0))
const allPicked = computed(() => chosen.value.length === props.items.length)

function toggleAll(value) {
  picked.value = value ? props.items.map(item => item.group) : []
}

function submit() {
  emit('download', chosen.value.map(({ group, version }) => ({ group, version })))
  emit('update:modelValue', false)
}
</script>

<template>
  <el-dialog :model-value="modelValue" title="批量下载运行库" width="480px" align-center @update:model-value="value => emit('update:modelValue', value)">
    <p class="dialog-copy">已勾好适合你显卡的推荐项。这里只下载，不会改动游戏；版本取自列表中当前选择的版本。</p>
    <el-checkbox class="batch-all" :model-value="allPicked" :indeterminate="chosen.length > 0 && !allPicked" @change="toggleAll">全选</el-checkbox>
    <el-checkbox-group v-model="picked" class="batch-list">
      <el-checkbox v-for="item in items" :key="item.group" :value="item.group">
        <span class="batch-name">{{ item.name }}<span v-if="item.recommended" class="badge is-accent">推荐</span></span>
        <small>{{ item.version }} · {{ item.sizeMb }} MB</small>
      </el-checkbox>
    </el-checkbox-group>
    <template #footer>
      <span class="batch-total">共 {{ chosen.length }} 项，{{ totalMb.toFixed(1) }} MB</span>
      <el-button @click="emit('update:modelValue', false)">取消</el-button>
      <el-button type="primary" :disabled="!chosen.length" @click="submit">开始下载</el-button>
    </template>
  </el-dialog>
</template>
