// 常用配置的中文说明。取值以 Core 的 Config.cpp 为准；模板里没有的项不会显示，所以旧版 Core 也能用。
const on = 'true'
const off = 'false'

export const bool = automatic => [
  { value: 'auto', label: automatic === undefined ? '自动' : `自动（${automatic ? '开' : '关'}）` },
  { value: on, label: '开' },
  { value: off, label: '关' }
]

const keys = automatic => [
  { value: 'auto', label: `自动（${automatic}）` },
  { value: '-1', label: '不使用' },
  { value: '0x2D', label: 'Insert' },
  { value: '0x24', label: 'Home' },
  { value: '0x23', label: 'End' },
  { value: '0x21', label: 'Page Up' },
  { value: '0x22', label: 'Page Down' },
  { value: '0x2E', label: 'Delete' },
  { value: '0x08', label: 'Backspace' },
  { value: '0xC0', label: '~（数字 1 左边）' },
  ...Array.from({ length: 12 }, (_, index) => ({ value: `0x${(0x70 + index).toString(16).toUpperCase()}`, label: `F${index + 1}` }))
]

const upscalers = {
  xess: 'XeSS', dlss: 'DLSS', dlss_12: 'DLSS（DX12 桥接）', ffx: 'FSR 3 / 4', ffx_12: 'FSR 3 / 4（DX12 桥接）',
  fsr31: 'FSR 3.1', fsr22: 'FSR 2.2', fsr21: 'FSR 2.1', fsr22_12: 'FSR 2.2（DX12 桥接）', fsr21_12: 'FSR 2.1（DX12 桥接）', xess_12: 'XeSS（DX12 桥接）'
}
const upscaler = (automatic, ...names) => [
  { value: 'auto', label: `自动（${automatic}）` },
  ...names.map(name => ({ value: name, label: upscalers[name] }))
]

const number = (min, max, step, automatic) => ({ type: 'number', min, max, step, automatic })

export const commonGroups = [
  {
    title: '日志',
    items: [
      { section: 'Log', key: 'LogLevel', label: '日志详细程度', help: '排查问题时选“最详细”。游戏目录里的日志会变得很大，用完记得调回来。', options: [
        { value: 'auto', label: '自动（最详细）' }, { value: '0', label: '最详细' }, { value: '1', label: '调试' },
        { value: '2', label: '一般信息' }, { value: '3', label: '只记警告和错误' }, { value: '4', label: '只记错误' }
      ] },
      { section: 'Log', key: 'LogToFile', label: '写入日志文件', options: bool(true) }
    ]
  },
  {
    title: '游戏内菜单',
    items: [
      { section: 'Menu', key: 'OverlayMenu', label: '启用菜单', help: '关闭后，OptiScaler 的帧生成功能也会一起停用。', options: bool(true) },
      { section: 'Menu', key: 'ShortcutKey', label: '打开菜单的按键', help: '按了没反应时，可以换成 F8 之类的键试试。', options: keys('Insert') },
      { section: 'Menu', key: 'Language', label: '菜单语言', options: [
        { value: 'auto', label: '自动（英文）' }, { value: '1', label: '简体中文' }, { value: '0', label: 'English' }
      ] },
      { section: 'Menu', key: 'Scale', label: '菜单大小', ...number(0.5, 2, 0.1, '1.0') },
      { section: 'Menu', key: 'UseHQFont', label: '高清字体', help: 'Vulkan 游戏里菜单变黑或打开就崩溃时，关掉试试。', options: bool(true) },
      { section: 'Menu', key: 'DisableSplash', label: '隐藏启动提示', options: bool(false) },
      { section: 'Menu', key: 'ShowFps', label: '显示帧率', options: bool(false) }
    ]
  },
  {
    title: '超分',
    items: [
      { section: 'Upscalers', key: 'Dx12Upscaler', label: 'DX12 游戏', options: upscaler('按显卡选择', 'dlss', 'ffx', 'xess', 'fsr22', 'fsr21') },
      { section: 'Upscalers', key: 'Dx11Upscaler', label: 'DX11 游戏', help: '要使用 DLSS 5，请选“DLSS（DX12 桥接）”。', options: upscaler('FSR 2.2', 'dlss_12', 'dlss', 'ffx_12', 'fsr31', 'fsr22', 'fsr22_12', 'fsr21_12', 'xess', 'xess_12') },
      { section: 'Upscalers', key: 'VulkanUpscaler', label: 'Vulkan 游戏', options: upscaler('FSR 2.2', 'dlss', 'ffx', 'ffx_12', 'xess', 'fsr22', 'fsr21', 'fsr21_12') }
    ]
  },
  {
    title: 'DLSS 5',
    items: [
      { section: 'DlssNr', key: 'Enabled', label: '启用 DLSS 5', help: '需要先部署 nvngx_dlssnr.dll。', options: bool(false) },
      { section: 'DlssNr', key: 'Intensity', label: '强度', ...number(0, 2, 0.05, '1.0') },
      { section: 'DlssNr', key: 'Style', label: '风格', options: [
        { value: 'auto', label: '自动（标准）' }, { value: '0', label: '标准' }, { value: '1', label: '自然' }, { value: '2', label: '电影' }
      ] },
      { section: 'DlssNr', key: 'WorkingScale', label: '处理分辨率', help: '相对画面的比例。调低更省性能，画质也会下降。', ...number(0.25, 2, 0.05, '1.0') }
    ]
  },
  {
    title: '帧生成与帧率',
    items: [
      { section: 'DLSSG', key: 'AdaMfgUnlock', label: 'RTX 40 多帧生成', help: '解锁 3X 及以上倍率，倍率仍在游戏里选择。', options: bool(true) },
      { section: 'DLSSG', key: 'AmpereMfgUnlock', label: 'RTX 20 / 30 多帧生成', help: '需要先部署 SM86 0.4.x，只支持 DX12。', options: bool(false) },
      { section: 'FrameGen', key: 'External', label: '帧生成交给游戏或其他工具', help: '开启后，OptiScaler 自己的帧生成会停用。', options: bool(false) },
      { section: 'Framerate', key: 'FramerateLimit', label: '帧率上限', help: '0 表示不限制。', ...number(0, 1000, 1, '不限制') }
    ]
  }
]
