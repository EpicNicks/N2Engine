// Auto-generated from protocol.json by generate_typescript.py - do not edit

/** protocol.json's version (major.minor.patch); Hello sends it, and the server answers with its own */
export const PROTOCOL_VERSION = "1.54.0";

// ==================== Types ====================

/** 16 numbers, column-major (element col * 4 + row) for column vectors: the translation is elements 12, 13, 14 */
export type Mat4 = number[];

export interface Vec3 {
  x: number;
  y: number;
  z: number;
}

export interface Quat {
  x: number;
  y: number;
  z: number;
  w: number;
}

export interface EntityInfo {
  id: string;
  name: string;
}

export interface SubsystemStatus {
  name: string;
  state: string;
  detail: string;
}

// ==================== JSON shapes (jsonTypes) ====================

export interface EditorEvent {
  seq: number;
  kind: string;
  level?: string;
  message?: string;
  time?: number;
  revision?: number;
  savedRevision?: number;
  path?: string;
  entityIds?: string[];
  full?: boolean;
  added?: string[];
  removed?: string[];
  modified?: string[];
  moved?: MovedAsset[];
  canUndo?: boolean;
  canRedo?: boolean;
  label?: string;
  redoLabel?: string;
  undoCount?: number;
  redoCount?: number;
  state?: string;
  frame?: number;
  uiRevision?: number;
  extension?: string;
  stage?: PrefabStageInfo;
}

export interface InputEvent {
  type: string;
  key?: string;
  button?: string;
  down?: boolean;
  x?: number;
  y?: number;
}

export interface AssetMove {
  from: string;
  to: string;
}

export interface MovedAsset {
  from: string;
  to: string;
  uuid?: string;
  type?: string;
}

export interface AssetsMovedResult {
  moved: MovedAsset[];
  warnings: string[];
}

export interface PrefabStageInfo {
  open: boolean;
  prefabUuid?: string;
  path?: string;
  name?: string;
  mode?: string;
  dirty?: boolean;
  revision?: number;
  savedRevision?: number;
  anchorEntityId?: string;
  contextAvailable?: boolean;
  rootLocked?: boolean;
  sceneName?: string;
  scenePath?: string;
  warnings?: string[];
  externalChange?: boolean;
  orphaned?: boolean;
}

export interface PrefabOverridesInfo {
  rootId: string;
  prefab: string;
  path: string;
  overrides: unknown[];
  removedObjects: string[];
  removedComponents: string[];
  addedComponents: unknown[];
  addedChildren: unknown[];
  linkPath?: PrefabLinkLevel[];
  applyTo?: unknown;
}

export interface PrefabLinkLevel {
  rootId: string;
  prefab: string;
  path: string;
}

export interface HistoryEntry {
  label: string;
  bytes: number;
}

export interface AutosaveInfo {
  exists: boolean;
  path?: string;
  size?: number;
  modified?: number;
}

export interface SubAssetInfo {
  key: string;
  uuid: string;
  type: string;
}

export interface AssetInfo {
  path: string;
  uuid: string;
  type: string;
  size: number;
  modified: number;
  subAssets?: SubAssetInfo[];
}

export interface AssetDetails {
  path: string;
  uuid: string;
  type: string;
  size: number;
  modified: number;
  subAssets?: SubAssetInfo[];
  customData: unknown;
  loaded: boolean;
}

export interface ProjectFile {
  formatVersion: number;
  name: string;
  projectId: string;
  engineVersion: string;
  startupScene: string;
  scenes: string[];
  settings: unknown;
}

export interface HierarchyNode {
  id: string;
  parentId: string;
  index: number;
  name: string;
  active: boolean;
  activeInHierarchy: boolean;
  layer: number;
  tag: string;
  components: string[];
  prefab?: string;
  linkDepth?: number;
  overridden?: boolean;
  prefabAdded?: boolean;
}

export interface EntityHeader {
  id: string;
  parentId: string;
  index: number;
  name: string;
  active: boolean;
  activeInHierarchy: boolean;
  layer: number;
  tag: string;
  prefab?: string;
  linkDepth?: number;
  overridden?: boolean;
  prefabAdded?: boolean;
  overrides?: string[];
}

export interface JsonVec3 {
  x: number;
  y: number;
  z: number;
}

export interface JsonQuat {
  x: number;
  y: number;
  z: number;
  w: number;
}

export interface EntityBounds {
  id: string;
  min: JsonVec3;
  max: JsonVec3;
}

export interface PickHitInfo {
  entityId: string;
  point: JsonVec3;
  distance: number;
  normal: JsonVec3;
}

export interface LocalTransform {
  position: JsonVec3;
  rotation: JsonQuat;
  scale: JsonVec3;
}

export interface EntityComponent {
  type: string;
  uuid: string;
  values: unknown;
  overrides?: string[];
  prefabAdded?: boolean;
}

export interface EntityDetails {
  header: EntityHeader;
  transform?: LocalTransform;
  components: EntityComponent[];
}

export interface FieldSchema {
  name: string;
  displayName: string;
  kind: string;
  typeName: string;
  hidden: boolean;
  readOnly: boolean;
  enumOptions?: string[];
  assetType?: string;
  assetPath?: string;
  min?: number;
  max?: number;
  tooltip?: string;
  container?: string;
  visibleWhen?: FieldCondition[];
}

export interface FieldCondition {
  field: string;
  equals: unknown[];
}

export interface ComponentSchema {
  typeName: string;
  singleton: boolean;
  fields: FieldSchema[];
  defaults?: unknown;
}

export interface EntityComponentType {
  typeName: string;
  whole: boolean;
  fields: FieldSchema[];
  defaults: unknown;
}

export interface EntityComponentTypesInfo {
  types: EntityComponentType[];
  problems: string[];
}

export interface StoreEntitySet {
  components: string[];
  count: number;
}

export interface StoreEntitySystem {
  name: string;
  stage: string;
}

export interface NavMeshInfo {
  path: string;
  tiles: number;
  polygons: number;
  triangles: number;
}

export interface DecisionInfo {
  kind: string;
  field?: string;
  state?: string;
  seconds?: number;
  states?: DecisionState[];
  nodes?: DecisionNode[];
}

export interface DecisionState {
  name: string;
  active: boolean;
  go?: string[];
  ends?: string;
  inner?: DecisionInfo;
}

export interface DecisionNode {
  type: string;
  name?: string;
  parent: number;
  status: string;
}

export interface AnimationClipInfo {
  name: string;
  duration: number;
}

export interface AnimationsInfo {
  clips: AnimationClipInfo[];
  clip: string;
  time: number;
}

export interface StoreEntityListInfo {
  total: number;
  matching: number;
  memoryBytes: number;
  open: boolean;
  sets: StoreEntitySet[];
  entities: string[];
  systems: StoreEntitySystem[];
}

export interface StoreEntityInfo {
  entity: string;
  components: unknown;
}

export interface ExtensionInfo {
  id: string;
  name: string;
  sha256: string;
  apiVersion: number;
  state: string;
  error?: string;
  capabilities: string[];
  itemCount: number;
}

export interface EditorExtensionsInfo {
  enabled: boolean;
  uiRevision: number;
  extensions: ExtensionInfo[];
}

export interface MenuForm {
  fields: FieldSchema[];
  defaults: unknown;
}

export interface MenuItemInfo {
  id: string;
  extension: string;
  path: string;
  title: string;
  enabledWhen: unknown;
  confirm?: string;
  minRole: string;
  form?: MenuForm;
}

export interface InspectorButtonInfo {
  id: string;
  label: string;
  minRole: string;
  form?: MenuForm;
}

export interface InspectorSectionInfo {
  componentType: string;
  extension: string;
  label: string;
  fields: FieldSchema[];
  buttons: InspectorButtonInfo[];
}

export interface EditorUiInfo {
  uiRevision: number;
  menuItems: MenuItemInfo[];
  inspectorSections: InspectorSectionInfo[];
}

export interface ExtensionResultInfo {
  message?: string;
  select?: string[];
  warnings?: string[];
}

export interface PhysicsBackendInfo {
  id: string;
  displayName: string;
  compiledIn: boolean;
  determinism: string;
  determinismDefault: string;
  features: string[];
  missingFeatures: string[];
  supportsSnapshot: boolean;
  supportsSetState: boolean;
  deterministicSelectable: boolean;
  note?: string;
}

export interface PhysicsBackendsInfo {
  current: string;
  configured: boolean;
  active: string;
  restartRequired: boolean;
  networkPreset: string;
  backends: PhysicsBackendInfo[];
}

export interface NetworkSettingRow {
  key: string;
  label: string;
  governed: boolean;
  locked: boolean;
  tunable: boolean;
  startupChecked: boolean;
  settingKey?: string;
  value: unknown;
  description: string;
  lostGuarantee?: string;
  current?: unknown;
  atPresetValue?: boolean;
  source: string;
}

export interface NetworkPresetInfo {
  id: string;
  label: string;
  summary: string;
  selected: boolean;
  selectable: boolean;
  unavailableReason?: string;
  rows: NetworkSettingRow[];
}

export interface NetworkNudge {
  show: boolean;
  reasons: string[];
  networkObjects: number;
  hint: string;
}

export interface NetworkSettingRange {
  key: string;
  min: number;
  max: number;
  default: number;
  integer: boolean;
}

export interface NetworkLostGuarantee {
  settingKey: string;
  rowKey: string;
  text: string;
}

export interface NetworkBackendInfo {
  selected: string;
  deterministicSelectable: string[];
}

export interface NetworkSettingsInfo {
  preset: string;
  customised: boolean;
  storedCustomised: boolean;
  tickRate: number;
  values: unknown;
  overrides: unknown;
  ranges: NetworkSettingRange[];
  lostGuarantees: NetworkLostGuarantee[];
  presets: NetworkPresetInfo[];
  backend: NetworkBackendInfo;
  nudge: NetworkNudge;
  problems: string[];
}

export interface NetworkRequirementFix {
  label: string;
  settings: unknown;
}

export interface NetworkRequirementInfo {
  id: string;
  text: string;
  met: boolean;
  detail: string;
  fix?: NetworkRequirementFix;
}

export interface NetworkValidationReport {
  preset: string;
  projectPreset: string;
  refused: boolean;
  unmet: number;
  summary: string;
  requirements: NetworkRequirementInfo[];
  warnings: string[];
  environment: unknown;
}

export interface ClipboardPayload {
  format: string;
  version: number;
  objectCount: number;
  entities: unknown[];
}

export interface LuaSyntaxResult {
  ok: boolean;
  line: number;
  column?: number;
  message: string;
}

export interface AudioPeak {
  min: number;
  max: number;
}

export interface AssetPreviewInfo {
  kind: string;
  uuid: string;
  path: string;
  modified: number;
  width?: number;
  height?: number;
  sourceWidth?: number;
  sourceHeight?: number;
  durationMs?: number;
  channels?: number;
  sampleRate?: number;
  peaks?: AudioPeak[];
}

export interface EngineStatsHost {
  kind: string;
  state: string;
  renderer?: string;
  timersEnabled: boolean;
  timeScale: number;
}

export interface EngineFrameRecord {
  frame: number;
  intervalMs: number;
  tickMs: number;
  fixedMs: number;
  fixedTicks: number;
  physicsMs: number;
  updateMs: number;
  audioMs: number;
  renderMs: number;
  commandsMs: number;
  renderRequestMs: number;
  readbackMs: number;
}

export interface EngineTiming {
  avg: number;
  p95: number;
  max: number;
}

export interface EngineStatsSummary {
  windowFrames: number;
  fps: number;
  tickMs: EngineTiming;
}

export interface EngineRenderStats {
  counters: boolean;
  drawCalls: number;
  triangles: number;
  vertices: number;
  framesRendered: number;
  width: number;
  height: number;
}

export interface EngineSceneStats {
  objects: number;
  activeObjects: number;
  components: number;
  luaComponents: number;
}

export interface EngineLuaStats {
  memoryBytes: number;
  memoryCapBytes: number;
}

export interface EnginePhysicsStats {
  backend: string;
  bodies?: number;
  staticBodies?: number;
  activeBodies?: number;
}

export interface EngineProcessStats {
  workingSetBytes: number;
  peakWorkingSetBytes?: number;
}

export interface EngineStats {
  host: EngineStatsHost;
  frame: number;
  frames: EngineFrameRecord[];
  summary: EngineStatsSummary;
  render?: EngineRenderStats;
  scene?: EngineSceneStats;
  lua?: EngineLuaStats;
  physics?: EnginePhysicsStats;
  process?: EngineProcessStats;
}

export interface ShaderParamInfo {
  name: string;
  type: string;
  default: unknown;
  slot?: number;
  label?: string;
  min?: number;
  max?: number;
}

export interface ShaderStateInfo {
  blend?: string;
  cull?: string;
  depthWrite?: boolean;
  queue?: string;
}

export interface ShaderCookInfo {
  status: string;
  message?: string;
  targets: string[];
  diagnostics: string[];
}

export interface ShaderInfo {
  path: string;
  uuid: string;
  name: string;
  usesLighting: boolean;
  state: ShaderStateInfo;
  params: ShaderParamInfo[];
  cook: ShaderCookInfo;
}

export interface PluginStatus {
  name: string;
  loaded: boolean;
  version?: string;
  reason?: string;
}

export interface PluginsInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  listError?: string;
  plugins: PluginStatus[];
}

export interface BuildLine {
  seq: number;
  text: string;
}

export interface BuildState {
  id: number;
  status: string;
  target: string;
  config: string;
  startedAtMs: number;
  endedAtMs?: number;
  exitCode?: number;
  error?: string;
  serving?: boolean;
  servePort?: number;
  firstSeq: number;
  nextSeq: number;
  lines: BuildLine[];
}

export interface BuildArtifactInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  detail?: string;
  owner?: string;
  ok: boolean;
  error?: string;
  name?: string;
  size?: number;
  buildId?: number;
  offset?: number;
}

export interface ProfileOptions {
  level?: string;
  warmupFrames?: number;
  frames?: number;
  seconds?: number;
  slowerThanMs?: number;
  framesBefore?: number;
  memoryMb?: number;
}

export interface ProfileInfo {
  available: boolean;
  ok: boolean;
  error?: string;
  id: number;
  state: string;
  frames: number;
  size?: number;
  endedBy?: string;
  offset?: number;
}

export interface PluginStoreInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  detail?: string;
  owner?: string;
  loads: boolean;
  builds: boolean;
  ok: boolean;
  error?: string;
  state?: PluginStoreState;
}

export interface PluginStoreState {
  id: number;
  status: string;
  action: string;
  name: string;
  version: string;
  error?: string;
  result?: unknown;
}

export interface RemotePlayInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  detail?: string;
  owner?: string;
  ok: boolean;
  error?: string;
  status: string;
  id?: number;
  codec?: string;
  width?: number;
  height?: number;
  fps?: number;
  bitrateKbps?: number;
  renderer?: string;
  port?: number;
  token?: string;
  note?: string;
}

export interface PortInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  detail?: string;
  owner?: string;
  ok: boolean;
  error?: string;
  stream?: number;
  accepted?: number;
  window?: number;
  closed?: boolean;
  ready?: number[];
  streams?: number;
}

export interface BuildInfo {
  allowed: boolean;
  gate: string;
  reason: string;
  detail?: string;
  owner?: string;
  ok: boolean;
  error?: string;
  events?: unknown[];
  state?: BuildState;
  files?: BuildFile[];
  totalBytes?: number;
  deleted?: string[];
  failed?: BuildDeleteFailure[];
}

export interface BuildFile {
  id: string;
  name: string;
  group: string;
  kind: string;
  size: number;
  modifiedMs: number;
  current: boolean;
}

export interface BuildDeleteFailure {
  id: string;
  error: string;
}

// ==================== Ids ====================

export const CommandType = {
  RenderFrame: 0x01,
  SetViewportSize: 0x02,
  GetAudio: 0x03,
  Hello: 0x04,
  PollEvents: 0x05,
  RenderFrameIfChanged: 0x06,
  SetCameraPosition: 0x10,
  GetCameraPosition: 0x12,
  SetEditorCamera: 0x13,
  GetEditorCamera: 0x14,
  PickEntity: 0x15,
  PickEntities: 0x4A,
  GetEntityBounds: 0x16,
  CreateScene: 0x20,
  LoadScene: 0x21,
  SaveScene: 0x22,
  DeleteScene: 0x23,
  GetCurrentScene: 0x24,
  OpenScene: 0x25,
  SaveSceneToFile: 0x26,
  NewScene: 0x27,
  GetHierarchy: 0x28,
  GetOpenScene: 0x29,
  CreateEntity: 0x30,
  DestroyEntity: 0x31,
  SetEntityTransform: 0x32,
  GetEntityTransform: 0x33,
  GetAllEntities: 0x34,
  CreateEntityEx: 0x35,
  SetEntityParent: 0x36,
  SetEntityProperties: 0x37,
  DuplicateEntity: 0x38,
  SerializeEntities: 0x3B,
  InstantiateEntities: 0x3C,
  GetEntity: 0x39,
  SetLocalTransform: 0x3A,
  CreateScript: 0x40,
  RescanAssets: 0x41,
  RevertPrefabOverrides: 0x42,
  ApplyPrefabOverrides: 0x43,
  ListAssets: 0xA0,
  GetAssetInfo: 0xA1,
  SetImportSettings: 0xA2,
  ReadTextAsset: 0xA3,
  WriteTextAsset: 0xA4,
  CreateScriptAsset: 0xA5,
  CreateFolder: 0xA6,
  GetEngineHealth: 0x50,
  GetComponentTypes: 0x60,
  AddComponent: 0x61,
  RemoveComponent: 0x62,
  SetComponentFields: 0x63,
  GetComponent: 0x64,
  GetEntityComponentTypes: 0x66,
  ListStoreEntities: 0x67,
  GetStoreEntities: 0x68,
  SetStoreEntityComponent: 0x69,
  BakeNavMesh: 0x6A,
  GetNavMesh: 0x6B,
  GetDecisions: 0x6C,
  GetAnimations: 0x6D,
  PreviewAnimation: 0x6E,
  GetLuaFields: 0x65,
  GetProjectInfo: 0x70,
  SetProjectSettings: 0x71,
  SetStartupScene: 0x72,
  SetBuildTargets: 0x73,
  SetBuildSettings: 0x74,
  ListEditorExtensions: 0x80,
  GetEditorUi: 0x81,
  ReloadEditorExtensions: 0x84,
  InvokeMenuItem: 0x82,
  InvokeInspectorAction: 0x83,
  Undo: 0x90,
  Redo: 0x91,
  BeginEditGroup: 0x92,
  EndEditGroup: 0x93,
  GetHistory: 0x94,
  GetAutosave: 0x95,
  RestoreAutosave: 0x96,
  DiscardAutosave: 0x97,
  FlushAutosave: 0x98,
  WritePlaySnapshot: 0xB0,
  SetPaused: 0xB1,
  Step: 0xB2,
  GetPlayState: 0xB3,
  SendInput: 0xB4,
  Shutdown: 0xFF,
  SetEditorViewOptions: 0x17,
  CheckLuaSyntax: 0xA7,
  GetAssetPreview: 0xA8,
  CreatePrefab: 0xA9,
  InstantiatePrefab: 0xAA,
  ApplyPrefab: 0xAB,
  UnpackPrefab: 0xAC,
  GetPhysicsBackends: 0xAD,
  SetPhysicsBackend: 0xAE,
  GetNetworkSettings: 0x51,
  SetNetworkSettings: 0x52,
  GetNetworkValidation: 0x53,
  MoveAsset: 0xAF,
  OpenPrefabStage: 0x2A,
  SetPrefabStageMode: 0x2B,
  SavePrefabStage: 0x2C,
  ClosePrefabStage: 0x2D,
  GetPrefabStage: 0x2E,
  GetPrefabOverrides: 0x2F,
  GetEngineStats: 0x54,
  StartProfile: 0xB6,
  StopProfile: 0xB7,
  GetProfile: 0xB8,
  GetShaderInfo: 0xB5,
  GetPlugins: 0x55,
  BuildList: 0x56,
  BuildDoctor: 0x57,
  BuildStart: 0x58,
  BuildCancel: 0x59,
  BuildArtifact: 0x5B,
  BuildFiles: 0x5C,
  BuildDelete: 0x5D,
  PortOpen: 0x44,
  PortData: 0x45,
  PortClose: 0x46,
  PluginStoreStart: 0x5E,
  GetPluginStore: 0x5F,
  RemotePlayStart: 0x47,
  RemotePlayStop: 0x48,
  GetRemotePlay: 0x49,
  GetBuildState: 0x5A,
} as const;

export type CommandType = typeof CommandType[keyof typeof CommandType];

export const ResponseType = {
  Ok: 0x00,
  Error: 0x01,
  FrameData: 0x02,
  CameraPosition: 0x03,
  EntityTransform: 0x04,
  EntityList: 0x05,
  EntityCreated: 0x06,
  SceneData: 0x07,
  ScriptData: 0x08,
  EngineHealth: 0x09,
  AudioSamples: 0x0A,
  ServerInfo: 0x0B,
  Events: 0x0C,
  SceneInfo: 0x0D,
  ProjectInfo: 0x0E,
  Hierarchy: 0x0F,
  EntityData: 0x10,
  ComponentTypes: 0x11,
  ComponentAdded: 0x12,
  ComponentData: 0x13,
  LuaFields: 0x14,
  EditResult: 0x15,
  History: 0x16,
  Autosave: 0x17,
  FrameUpdate: 0x18,
  EditorCamera: 0x19,
  PickResult: 0x1A,
  Bounds: 0x1B,
  AssetList: 0xA0,
  AssetDetail: 0xA1,
  TextData: 0xA2,
  AssetCreated: 0xA3,
  PlaySnapshot: 0xB0,
  PlayState: 0xB1,
  ErrorCoded: 0x1C,
  EditorExtensions: 0x1D,
  EditorUi: 0x1E,
  ExtensionResult: 0x1F,
  LuaSyntax: 0x20,
  AssetPreview: 0xA4,
  SerializedEntities: 0x21,
  EntitiesCreated: 0x22,
  PhysicsBackends: 0x23,
  NetworkSettings: 0x24,
  NetworkValidation: 0x25,
  AssetsMoved: 0xA5,
  PrefabStageInfo: 0x26,
  EngineStats: 0x27,
  ShaderInfo: 0x28,
  PrefabOverrides: 0x29,
  Plugins: 0x2A,
  Build: 0x2B,
  BuildArtifact: 0x2C,
  Port: 0x2D,
  RemotePlay: 0x2E,
  PickResults: 0x2F,
  EntityComponentTypes: 0x30,
  StoreEntityList: 0x31,
  StoreEntities: 0x32,
  NavMesh: 0x33,
  Decisions: 0x34,
  Animations: 0x35,
  PluginStore: 0x36,
  Profile: 0x37,
} as const;

export type ResponseType = typeof ResponseType[keyof typeof ResponseType];

/** The response each command answers with when it succeeds (any command may answer Error instead) */
export const CommandResponse = {
  RenderFrame: "FrameData",
  SetViewportSize: "Ok",
  GetAudio: "AudioSamples",
  Hello: "ServerInfo",
  PollEvents: "Events",
  RenderFrameIfChanged: "FrameUpdate",
  SetCameraPosition: "Ok",
  GetCameraPosition: "CameraPosition",
  SetEditorCamera: "Ok",
  GetEditorCamera: "EditorCamera",
  PickEntity: "PickResult",
  PickEntities: "PickResults",
  GetEntityBounds: "Bounds",
  CreateScene: "SceneData",
  LoadScene: "Ok",
  SaveScene: "SceneData",
  DeleteScene: "Ok",
  GetCurrentScene: "SceneData",
  OpenScene: "SceneInfo",
  SaveSceneToFile: "SceneInfo",
  NewScene: "SceneInfo",
  GetHierarchy: "Hierarchy",
  GetOpenScene: "SceneInfo",
  CreateEntity: "EntityCreated",
  DestroyEntity: "Ok",
  SetEntityTransform: "Ok",
  GetEntityTransform: "EntityTransform",
  GetAllEntities: "EntityList",
  CreateEntityEx: "EntityCreated",
  SetEntityParent: "Ok",
  SetEntityProperties: "Ok",
  DuplicateEntity: "EntityCreated",
  SerializeEntities: "SerializedEntities",
  InstantiateEntities: "EntitiesCreated",
  GetEntity: "EntityData",
  SetLocalTransform: "Ok",
  CreateScript: "ScriptData",
  RescanAssets: "Ok",
  RevertPrefabOverrides: "Ok",
  ApplyPrefabOverrides: "Ok",
  ListAssets: "AssetList",
  GetAssetInfo: "AssetDetail",
  SetImportSettings: "Ok",
  ReadTextAsset: "TextData",
  WriteTextAsset: "Ok",
  CreateScriptAsset: "AssetCreated",
  CreateFolder: "Ok",
  GetEngineHealth: "EngineHealth",
  GetComponentTypes: "ComponentTypes",
  AddComponent: "ComponentAdded",
  RemoveComponent: "Ok",
  SetComponentFields: "ComponentData",
  GetComponent: "ComponentData",
  GetEntityComponentTypes: "EntityComponentTypes",
  ListStoreEntities: "StoreEntityList",
  GetStoreEntities: "StoreEntities",
  SetStoreEntityComponent: "StoreEntities",
  BakeNavMesh: "AssetCreated",
  GetNavMesh: "NavMesh",
  GetDecisions: "Decisions",
  GetAnimations: "Animations",
  PreviewAnimation: "Ok",
  GetLuaFields: "LuaFields",
  GetProjectInfo: "ProjectInfo",
  SetProjectSettings: "ProjectInfo",
  SetStartupScene: "ProjectInfo",
  SetBuildTargets: "ProjectInfo",
  SetBuildSettings: "ProjectInfo",
  ListEditorExtensions: "EditorExtensions",
  GetEditorUi: "EditorUi",
  ReloadEditorExtensions: "EditorExtensions",
  InvokeMenuItem: "ExtensionResult",
  InvokeInspectorAction: "ExtensionResult",
  Undo: "EditResult",
  Redo: "EditResult",
  BeginEditGroup: "Ok",
  EndEditGroup: "Ok",
  GetHistory: "History",
  GetAutosave: "Autosave",
  RestoreAutosave: "SceneInfo",
  DiscardAutosave: "Ok",
  FlushAutosave: "Autosave",
  WritePlaySnapshot: "PlaySnapshot",
  SetPaused: "Ok",
  Step: "Ok",
  GetPlayState: "PlayState",
  SendInput: "Ok",
  Shutdown: "Ok",
  SetEditorViewOptions: "Ok",
  CheckLuaSyntax: "LuaSyntax",
  GetAssetPreview: "AssetPreview",
  CreatePrefab: "AssetCreated",
  InstantiatePrefab: "EntityCreated",
  ApplyPrefab: "Ok",
  UnpackPrefab: "Ok",
  GetPhysicsBackends: "PhysicsBackends",
  SetPhysicsBackend: "PhysicsBackends",
  GetNetworkSettings: "NetworkSettings",
  SetNetworkSettings: "NetworkSettings",
  GetNetworkValidation: "NetworkValidation",
  MoveAsset: "AssetsMoved",
  OpenPrefabStage: "PrefabStageInfo",
  SetPrefabStageMode: "PrefabStageInfo",
  SavePrefabStage: "PrefabStageInfo",
  ClosePrefabStage: "PrefabStageInfo",
  GetPrefabStage: "PrefabStageInfo",
  GetPrefabOverrides: "PrefabOverrides",
  GetEngineStats: "EngineStats",
  StartProfile: "Profile",
  StopProfile: "Profile",
  GetProfile: "Profile",
  GetShaderInfo: "ShaderInfo",
  GetPlugins: "Plugins",
  BuildList: "Build",
  BuildDoctor: "Build",
  BuildStart: "Build",
  BuildCancel: "Build",
  BuildArtifact: "BuildArtifact",
  BuildFiles: "Build",
  BuildDelete: "Build",
  PortOpen: "Port",
  PortData: "Port",
  PortClose: "Port",
  PluginStoreStart: "PluginStore",
  GetPluginStore: "PluginStore",
  RemotePlayStart: "RemotePlay",
  RemotePlayStop: "RemotePlay",
  GetRemotePlay: "RemotePlay",
  GetBuildState: "Build",
} as const;

// ==================== Messages ====================

export interface SetViewportSizeRequest {
  width: number;
  height: number;
}

export interface HelloRequest {
  clientName: string;
  protocolVersion: string;
  token: string;
  errorCodes: boolean;
  user: string;
  yield: boolean;
}

export interface PollEventsRequest {
  epoch: number;
  afterSeq: number;
  maxEvents: number;
}

export interface RenderFrameIfChangedRequest {
  sinceRevision: number;
}

export interface SetCameraPositionRequest {
  x: number;
  y: number;
  z: number;
}

export interface SetEditorCameraRequest {
  position: Vec3;
  rotation: Quat;
  fovY: number;
  orthographic: boolean;
  orthoSize: number;
  nearPlane: number;
  farPlane: number;
}

export interface PickEntityRequest {
  x: number;
  y: number;
  includeInactive: boolean;
}

export interface PickEntitiesRequest {
  x: number;
  y: number;
  includeInactive: boolean;
  maxHits: number;
}

export interface GetEntityBoundsRequest {
  entityIds: string[];
}

export interface CreateSceneRequest {
  name: string;
}

export interface LoadSceneRequest {
  sceneJson: string;
}

export interface DeleteSceneRequest {
  sceneName: string;
}

export interface OpenSceneRequest {
  path: string;
}

export interface SaveSceneToFileRequest {
  path: string;
}

export interface NewSceneRequest {
  path: string;
  name: string;
}

export interface CreateEntityRequest {
  name: string;
}

export interface DestroyEntityRequest {
  entityId: string;
}

export interface SetEntityTransformRequest {
  entityId: string;
  position: Vec3;
  rotation: Vec3;
  scale: Vec3;
}

export interface GetEntityTransformRequest {
  entityId: string;
}

export interface CreateEntityExRequest {
  name: string;
  parentId: string;
  siblingIndex: number;
  preset: string;
}

export interface SetEntityParentRequest {
  entityId: string;
  parentId: string;
  siblingIndex: number;
  keepWorldTransform: boolean;
}

export interface SetEntityPropertiesRequest {
  entityId: string;
  properties: unknown;
}

export interface DuplicateEntityRequest {
  entityId: string;
}

export interface SerializeEntitiesRequest {
  ids: unknown;
}

export interface InstantiateEntitiesRequest {
  clipboard: string;
  parentId: string;
  siblingIndex: number;
  keepExternalRefs: boolean;
}

export interface GetEntityRequest {
  entityId: string;
}

export interface SetLocalTransformRequest {
  entityId: string;
  position: Vec3;
  rotation: Quat;
  scale: Vec3;
}

export interface CreateScriptRequest {
  name: string;
}

export interface RevertPrefabOverridesRequest {
  entityId: string;
  targets: unknown;
}

export interface ApplyPrefabOverridesRequest {
  entityId: string;
  targets: unknown;
  level: number;
}

export interface ListAssetsRequest {
  folder: string;
  recursive: boolean;
}

export interface GetAssetInfoRequest {
  uuidOrPath: string;
}

export interface SetImportSettingsRequest {
  path: string;
  customData: unknown;
}

export interface ReadTextAssetRequest {
  path: string;
}

export interface WriteTextAssetRequest {
  path: string;
  text: string;
}

export interface CreateScriptAssetRequest {
  path: string;
  className: string;
}

export interface CreateFolderRequest {
  path: string;
}

export interface AddComponentRequest {
  entityId: string;
  typeName: string;
}

export interface RemoveComponentRequest {
  entityId: string;
  componentId: string;
}

export interface SetComponentFieldsRequest {
  entityId: string;
  componentId: string;
  values: unknown;
}

export interface GetComponentRequest {
  entityId: string;
  componentId: string;
}

export interface ListStoreEntitiesRequest {
  components: string[];
  maxEntities: number;
}

export interface GetStoreEntitiesRequest {
  entities: string[];
}

export interface SetStoreEntityComponentRequest {
  entity: string;
  component: string;
  value: unknown;
}

export interface BakeNavMeshRequest {
  entityId: string;
  componentId: string;
  path: string;
  overwrite: boolean;
}

export interface GetNavMeshRequest {
  entityId: string;
  componentId: string;
  maxTriangles: number;
}

export interface GetDecisionsRequest {
  entityId: string;
  componentId: string;
}

export interface GetAnimationsRequest {
  entityId: string;
  componentId: string;
}

export interface PreviewAnimationRequest {
  entityId: string;
  componentId: string;
  clip: string;
  time: number;
}

export interface GetLuaFieldsRequest {
  entityId: string;
  componentId: string;
}

export interface SetProjectSettingsRequest {
  settings: unknown;
}

export interface SetStartupSceneRequest {
  path: string;
}

export interface SetBuildTargetsRequest {
  targets: unknown;
}

export interface SetBuildSettingsRequest {
  settings: unknown;
}

export interface InvokeMenuItemRequest {
  itemId: string;
  selection: unknown;
  params: unknown;
  uiRevision: number;
}

export interface InvokeInspectorActionRequest {
  componentId: string;
  actionId: string;
  params: unknown;
  uiRevision: number;
}

export interface BeginEditGroupRequest {
  label: string;
}

export interface WritePlaySnapshotRequest {
  scenePath: string;
}

export interface SetPausedRequest {
  paused: boolean;
}

export interface StepRequest {
  frames: number;
}

export interface SendInputRequest {
  events: InputEvent[];
}

export interface SetEditorViewOptionsRequest {
  wireframe: boolean;
  ui: boolean;
  uiWidth: number;
  uiHeight: number;
}

export interface CheckLuaSyntaxRequest {
  text: string;
  chunkName: string;
}

export interface GetAssetPreviewRequest {
  uuidOrPath: string;
  maxSize: number;
}

export interface CreatePrefabRequest {
  entityId: string;
  path: string;
  overwrite: boolean;
}

export interface InstantiatePrefabRequest {
  uuidOrPath: string;
  parentId: string;
  siblingIndex: number;
  hasPosition: boolean;
  position: Vec3;
}

export interface ApplyPrefabRequest {
  entityId: string;
}

export interface UnpackPrefabRequest {
  entityId: string;
  completely: boolean;
}

export interface SetPhysicsBackendRequest {
  backend: string;
}

export interface SetNetworkSettingsRequest {
  preset: string;
  settings: unknown;
}

export interface GetNetworkValidationRequest {
  preset: string;
}

export interface MoveAssetRequest {
  moves: AssetMove[];
}

export interface OpenPrefabStageRequest {
  uuidOrPath: string;
  mode: string;
  anchorEntityId: string;
}

export interface SetPrefabStageModeRequest {
  mode: string;
}

export interface ClosePrefabStageRequest {
  discard: boolean;
}

export interface GetPrefabOverridesRequest {
  entityId: string;
}

export interface GetEngineStatsRequest {
  sinceFrame: number;
}

export interface StartProfileRequest {
  options: ProfileOptions;
}

export interface GetProfileRequest {
  id: number;
  offset: number;
  maxBytes: number;
}

export interface GetShaderInfoRequest {
  uuidOrPath: string;
}

export interface BuildDoctorRequest {
  target: string;
}

export interface BuildStartRequest {
  target: string;
  config: string;
  archive: string;
  serve: boolean;
}

export interface BuildArtifactRequest {
  buildId: number;
  offset: number;
  maxBytes: number;
}

export interface BuildDeleteRequest {
  ids: string[];
}

export interface PortOpenRequest {
  target: string;
}

export interface PortDataRequest {
  stream: number;
  maxBytes: number;
  data: Uint8Array;
}

export interface PortCloseRequest {
  stream: number;
}

export interface PluginStoreStartRequest {
  action: string;
  name: string;
  version: string;
}

export interface RemotePlayStartRequest {
  scenePath: string;
  codec: string;
  width: number;
  height: number;
  fps: number;
  bitrateKbps: number;
}

export interface GetBuildStateRequest {
  afterSeq: number;
}

/** Ok has no payload */
export type OkResponse = Record<string, never>;

/** Error's payload is the message's raw UTF-8 bytes (not a length-prefixed string) */
export interface ErrorResponse {
  message: string;
}

export interface FrameDataResponse {
  width: number;
  height: number;
  pixels: Uint8Array;
}

export interface AudioSamplesResponse {
  sampleRate: number;
  channels: number;
  sampleFormat: string;
  frameCount: number;
  droppedFrames: number;
  samples: Uint8Array;
}

export interface ServerInfoResponse {
  protocolVersion: string;
  engineVersion: string;
  capabilities: string[];
  projectLoaded: boolean;
  readOnly: boolean;
  user: string;
  role: string;
}

export interface EventsResponse {
  epoch: number;
  nextSeq: number;
  dropped: number;
  events: EditorEvent[];
}

export interface FrameUpdateResponse {
  revision: number;
  modified: boolean;
  width: number;
  height: number;
  pixels: Uint8Array;
}

export interface CameraPositionResponse {
  x: number;
  y: number;
  z: number;
}

export interface EditorCameraResponse {
  position: Vec3;
  rotation: Quat;
  fovY: number;
  orthographic: boolean;
  orthoSize: number;
  nearPlane: number;
  farPlane: number;
  view: Mat4;
  projection: Mat4;
}

export interface PickResultResponse {
  entityId: string;
  point: Vec3;
  distance: number;
  normal: Vec3;
}

export interface PickResultsResponse {
  hits: PickHitInfo[];
}

export interface BoundsResponse {
  bounds: EntityBounds[];
}

export interface SceneDataResponse {
  sceneJson: string;
}

export interface SceneInfoResponse {
  path: string;
  name: string;
  uuid: string;
  revision: number;
  savedRevision: number;
}

export interface HierarchyResponse {
  revision: number;
  nodes: HierarchyNode[];
}

export interface EntityCreatedResponse {
  entityId: string;
}

export interface EntityTransformResponse {
  position: Vec3;
  rotation: Vec3;
  scale: Vec3;
}

export interface EntityListResponse {
  count: number;
  entities: EntityInfo[];
}

export interface SerializedEntitiesResponse {
  clipboard: ClipboardPayload;
}

export interface EntitiesCreatedResponse {
  ids: string[];
}

export interface EntityDataResponse {
  entity: EntityDetails;
  worldMatrix: Mat4;
}

export interface ScriptDataResponse {
  scriptTemplate: string;
}

export interface AssetListResponse {
  folders: string[];
  assets: AssetInfo[];
}

export interface AssetDetailResponse {
  info: AssetDetails;
}

export interface TextDataResponse {
  text: string;
}

export interface AssetCreatedResponse {
  path: string;
  uuid: string;
}

export interface EngineHealthResponse {
  healthy: boolean;
  count: number;
  subsystems: SubsystemStatus[];
}

export interface ComponentTypesResponse {
  types: ComponentSchema[];
}

export interface ComponentAddedResponse {
  componentId: string;
  values: unknown;
}

export interface ComponentDataResponse {
  values: unknown;
}

export interface EntityComponentTypesResponse {
  info: EntityComponentTypesInfo;
}

export interface StoreEntityListResponse {
  list: StoreEntityListInfo;
}

export interface StoreEntitiesResponse {
  entities: StoreEntityInfo[];
}

export interface NavMeshResponse {
  info: NavMeshInfo;
  triangles: Uint8Array;
}

export interface DecisionsResponse {
  decisions: DecisionInfo[];
}

export interface AnimationsResponse {
  info: AnimationsInfo;
}

export interface LuaFieldsResponse {
  schema: ComponentSchema;
}

export interface ProjectInfoResponse {
  rootPath: string;
  userDataPath: string;
  project: ProjectFile;
}

export interface EditorExtensionsResponse {
  info: EditorExtensionsInfo;
}

export interface EditorUiResponse {
  ui: EditorUiInfo;
}

export interface ExtensionResultResponse {
  label: string;
  revision: number;
  canUndo: boolean;
  canRedo: boolean;
  savedRevision: number;
  result: ExtensionResultInfo;
}

export interface EditResultResponse {
  label: string;
  revision: number;
  canUndo: boolean;
  canRedo: boolean;
  savedRevision: number;
}

export interface HistoryResponse {
  cursor: number;
  entries: HistoryEntry[];
}

export interface AutosaveResponse {
  info: AutosaveInfo;
}

export interface PlaySnapshotResponse {
  file: string;
}

export interface PlayStateResponse {
  state: string;
  frame: number;
  time: number;
}

export interface LuaSyntaxResponse {
  result: LuaSyntaxResult;
}

export interface AssetPreviewResponse {
  info: AssetPreviewInfo;
  pixels: Uint8Array;
}

export interface PhysicsBackendsResponse {
  info: PhysicsBackendsInfo;
}

export interface NetworkSettingsResponse {
  info: NetworkSettingsInfo;
}

export interface NetworkValidationResponse {
  report: NetworkValidationReport;
}

export interface AssetsMovedResponse {
  result: AssetsMovedResult;
}

export interface PrefabStageInfoResponse {
  info: PrefabStageInfo;
}

export interface PrefabOverridesResponse {
  info: PrefabOverridesInfo;
}

export interface EngineStatsResponse {
  stats: EngineStats;
}

export interface ProfileResponse {
  info: ProfileInfo;
  data: Uint8Array;
}

export interface ShaderInfoResponse {
  info: ShaderInfo;
}

export interface PluginsResponse {
  info: PluginsInfo;
}

export interface BuildResponse {
  info: BuildInfo;
}

export interface BuildArtifactResponse {
  info: BuildArtifactInfo;
  data: Uint8Array;
}

export interface PortResponse {
  info: PortInfo;
  data: Uint8Array;
}

export interface PluginStoreResponse {
  info: PluginStoreInfo;
}

export interface RemotePlayResponse {
  info: RemotePlayInfo;
}

export interface ErrorCodedResponse {
  message: string;
  code: string;
}

// ==================== Codec runtime ====================

const textEncoder = new TextEncoder();
// ignoreBOM: true keeps a leading U+FEFF (the default strips it, so a text that starts with a BOM would not round-trip)
const textDecoder = new TextDecoder("utf-8", { ignoreBOM: true });

/** Builds a payload: little-endian numbers, uint32-length-prefixed UTF-8 strings */
export class ProtocolWriter {
  private buffer: Uint8Array = new Uint8Array(64);
  private view: DataView = new DataView(this.buffer.buffer);
  private length = 0;

  u8(value: number): void {
    checkInteger(value, 0, 0xff, "uint8");
    this.reserve(1);
    this.view.setUint8(this.length, value);
    this.length += 1;
  }

  u32(value: number): void {
    checkInteger(value, 0, 0xffffffff, "uint32");
    this.reserve(4);
    this.view.setUint32(this.length, value, true);
    this.length += 4;
  }

  i32(value: number): void {
    checkInteger(value, -0x80000000, 0x7fffffff, "int32");
    this.reserve(4);
    this.view.setInt32(this.length, value, true);
    this.length += 4;
  }

  /** Rounded to the nearest float32 */
  f32(value: number): void {
    this.reserve(4);
    this.view.setFloat32(this.length, value, true);
    this.length += 4;
  }

  bool(value: boolean): void {
    this.u8(value ? 1 : 0);
  }

  string(value: string): void {
    const bytes = textEncoder.encode(value);
    this.u32(bytes.length);
    this.bytes(bytes);
  }

  /** JSON.stringify's text, as a string */
  json(value: unknown): void {
    const text = JSON.stringify(value);
    if (text === undefined) {
      throw new TypeError("Value has no JSON representation");
    }
    this.string(text);
  }

  /** 16 numbers, column-major */
  mat4(value: Mat4): void {
    if (value.length !== 16) {
      throw new RangeError(`A mat4 has 16 elements, not ${value.length}`);
    }
    for (const element of value) {
      this.f32(element);
    }
  }

  /** Raw bytes, no length prefix */
  bytes(value: Uint8Array): void {
    this.reserve(value.length);
    this.buffer.set(value, this.length);
    this.length += value.length;
  }

  /** The bytes written so far (a copy) */
  finish(): Uint8Array {
    return this.buffer.slice(0, this.length);
  }

  private reserve(count: number): void {
    const needed = this.length + count;
    if (needed <= this.buffer.length) {
      return;
    }
    let size = this.buffer.length * 2;
    while (size < needed) {
      size *= 2;
    }
    const grown = new Uint8Array(size);
    grown.set(this.buffer.subarray(0, this.length));
    this.buffer = grown;
    this.view = new DataView(grown.buffer);
  }
}

/** Reads a payload; reading past its end throws a RangeError, as the server's BufferReader does */
export class ProtocolReader {
  private readonly data: Uint8Array;
  private readonly view: DataView;
  private offset = 0;

  constructor(data: Uint8Array) {
    this.data = data;
    this.view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  }

  get remaining(): number {
    return this.data.length - this.offset;
  }

  u8(): number {
    this.require(1);
    const value = this.view.getUint8(this.offset);
    this.offset += 1;
    return value;
  }

  u32(): number {
    this.require(4);
    const value = this.view.getUint32(this.offset, true);
    this.offset += 4;
    return value;
  }

  i32(): number {
    this.require(4);
    const value = this.view.getInt32(this.offset, true);
    this.offset += 4;
    return value;
  }

  f32(): number {
    this.require(4);
    const value = this.view.getFloat32(this.offset, true);
    this.offset += 4;
    return value;
  }

  /** Any non-zero byte is true */
  bool(): boolean {
    return this.u8() !== 0;
  }

  string(): string {
    const length = this.u32();
    return textDecoder.decode(this.take(length));
  }

  /** A string holding JSON text, parsed */
  json(): unknown {
    return JSON.parse(this.string());
  }

  mat4(): Mat4 {
    const value: number[] = [];
    for (let i = 0; i < 16; i++) {
      value.push(this.f32());
    }
    return value;
  }

  /** The rest of the payload: a view into it, not a copy */
  rest(): Uint8Array {
    return this.take(this.remaining);
  }

  private take(count: number): Uint8Array {
    this.require(count);
    const value = this.data.subarray(this.offset, this.offset + count);
    this.offset += count;
    return value;
  }

  private require(count: number): void {
    if (count > this.remaining) {
      throw new RangeError(`Malformed payload: read of ${count} bytes with ${this.remaining} remaining`);
    }
  }
}

function checkInteger(value: number, min: number, max: number, type: string): void {
  if (!Number.isInteger(value) || value < min || value > max) {
    throw new RangeError(`${value} is not a ${type}`);
  }
}

function readArray<T>(reader: ProtocolReader, count: number, read: (reader: ProtocolReader) => T): T[] {
  const values: T[] = [];
  for (let i = 0; i < count; i++) {
    values.push(read(reader));
  }
  return values;
}

/** Bytes in a frame header: [type: uint8][payload length: uint32] */
export const FRAME_HEADER_BYTES = 5;

/** A whole frame: the header, then the payload */
export function encodeFrame(type: number, payload: Uint8Array): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u8(type);
  writer.u32(payload.length);
  writer.bytes(payload);
  return writer.finish();
}

/**
 * The first complete frame at the start of data, and its size in bytes; null until all of it has arrived.
 * The payload is a view into data, not a copy.
 */
export function decodeFrame(data: Uint8Array): { type: number; payload: Uint8Array; size: number } | null {
  if (data.length < FRAME_HEADER_BYTES) {
    return null;
  }
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const length = view.getUint32(1, true);
  const size = FRAME_HEADER_BYTES + length;
  if (data.length < size) {
    return null;
  }
  return { type: view.getUint8(0), payload: data.subarray(FRAME_HEADER_BYTES, size), size };
}

/** major.minor.patch as numbers; null for anything else */
export function parseProtocolVersion(version: string): { major: number; minor: number; patch: number } | null {
  const match = /^(\d+)\.(\d+)\.(\d+)$/.exec(version);
  if (!match) {
    return null;
  }
  return { major: Number(match[1]), minor: Number(match[2]), patch: Number(match[3]) };
}

/**
 * Whether a server speaking version can talk to this client: the same major version. A server with a newer minor
 * version has commands this client doesn't know; one with an older minor version lacks some this client knows.
 */
export function isProtocolCompatible(version: string): boolean {
  const theirs = parseProtocolVersion(version);
  const ours = parseProtocolVersion(PROTOCOL_VERSION);
  return theirs !== null && ours !== null && theirs.major === ours.major;
}

// ==================== Codecs ====================

export function writeVec3(writer: ProtocolWriter, value: Vec3): void {
  writer.f32(value.x);
  writer.f32(value.y);
  writer.f32(value.z);
}

export function readVec3(reader: ProtocolReader): Vec3 {
  return { x: reader.f32(), y: reader.f32(), z: reader.f32() };
}

export function writeQuat(writer: ProtocolWriter, value: Quat): void {
  writer.f32(value.x);
  writer.f32(value.y);
  writer.f32(value.z);
  writer.f32(value.w);
}

export function readQuat(reader: ProtocolReader): Quat {
  return { x: reader.f32(), y: reader.f32(), z: reader.f32(), w: reader.f32() };
}

export function writeEntityInfo(writer: ProtocolWriter, value: EntityInfo): void {
  writer.string(value.id);
  writer.string(value.name);
}

export function readEntityInfo(reader: ProtocolReader): EntityInfo {
  return { id: reader.string(), name: reader.string() };
}

export function writeSubsystemStatus(writer: ProtocolWriter, value: SubsystemStatus): void {
  writer.string(value.name);
  writer.string(value.state);
  writer.string(value.detail);
}

export function readSubsystemStatus(reader: ProtocolReader): SubsystemStatus {
  return { name: reader.string(), state: reader.string(), detail: reader.string() };
}

/** SetViewportSize's request payload (without the frame header) */
export function encodeSetViewportSizeRequest(value: SetViewportSizeRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.i32(value.width);
  writer.i32(value.height);
  return writer.finish();
}

/** Reads SetViewportSize's request payload; bytes after the last field are ignored */
export function decodeSetViewportSizeRequest(payload: Uint8Array): SetViewportSizeRequest {
  const reader = new ProtocolReader(payload);
  const width = reader.i32();
  const height = reader.i32();
  return { width, height };
}

/** Hello's request payload (without the frame header) */
export function encodeHelloRequest(value: HelloRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.clientName);
  writer.string(value.protocolVersion);
  writer.string(value.token);
  writer.bool(value.errorCodes);
  writer.string(value.user);
  writer.bool(value.yield);
  return writer.finish();
}

/** Reads Hello's request payload; bytes after the last field are ignored */
export function decodeHelloRequest(payload: Uint8Array): HelloRequest {
  const reader = new ProtocolReader(payload);
  const clientName = reader.string();
  const protocolVersion = reader.string();
  const token = reader.string();
  const errorCodes = reader.remaining > 0 ? reader.bool() : false;
  const user = reader.remaining > 0 ? reader.string() : "";
  const yield_ = reader.remaining > 0 ? reader.bool() : false;
  return { clientName, protocolVersion, token, errorCodes, user, yield: yield_ };
}

/** PollEvents's request payload (without the frame header) */
export function encodePollEventsRequest(value: PollEventsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.epoch);
  writer.u32(value.afterSeq);
  writer.u32(value.maxEvents);
  return writer.finish();
}

/** Reads PollEvents's request payload; bytes after the last field are ignored */
export function decodePollEventsRequest(payload: Uint8Array): PollEventsRequest {
  const reader = new ProtocolReader(payload);
  const epoch = reader.u32();
  const afterSeq = reader.u32();
  const maxEvents = reader.u32();
  return { epoch, afterSeq, maxEvents };
}

/** RenderFrameIfChanged's request payload (without the frame header) */
export function encodeRenderFrameIfChangedRequest(value: RenderFrameIfChangedRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.sinceRevision);
  return writer.finish();
}

/** Reads RenderFrameIfChanged's request payload; bytes after the last field are ignored */
export function decodeRenderFrameIfChangedRequest(payload: Uint8Array): RenderFrameIfChangedRequest {
  const reader = new ProtocolReader(payload);
  const sinceRevision = reader.u32();
  return { sinceRevision };
}

/** SetCameraPosition's request payload (without the frame header) */
export function encodeSetCameraPositionRequest(value: SetCameraPositionRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.f32(value.x);
  writer.f32(value.y);
  writer.f32(value.z);
  return writer.finish();
}

/** Reads SetCameraPosition's request payload; bytes after the last field are ignored */
export function decodeSetCameraPositionRequest(payload: Uint8Array): SetCameraPositionRequest {
  const reader = new ProtocolReader(payload);
  const x = reader.f32();
  const y = reader.f32();
  const z = reader.f32();
  return { x, y, z };
}

/** SetEditorCamera's request payload (without the frame header) */
export function encodeSetEditorCameraRequest(value: SetEditorCameraRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writeVec3(writer, value.position);
  writeQuat(writer, value.rotation);
  writer.f32(value.fovY);
  writer.bool(value.orthographic);
  writer.f32(value.orthoSize);
  writer.f32(value.nearPlane);
  writer.f32(value.farPlane);
  return writer.finish();
}

/** Reads SetEditorCamera's request payload; bytes after the last field are ignored */
export function decodeSetEditorCameraRequest(payload: Uint8Array): SetEditorCameraRequest {
  const reader = new ProtocolReader(payload);
  const position = readVec3(reader);
  const rotation = readQuat(reader);
  const fovY = reader.f32();
  const orthographic = reader.bool();
  const orthoSize = reader.f32();
  const nearPlane = reader.f32();
  const farPlane = reader.f32();
  return { position, rotation, fovY, orthographic, orthoSize, nearPlane, farPlane };
}

/** PickEntity's request payload (without the frame header) */
export function encodePickEntityRequest(value: PickEntityRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.f32(value.x);
  writer.f32(value.y);
  writer.bool(value.includeInactive);
  return writer.finish();
}

/** Reads PickEntity's request payload; bytes after the last field are ignored */
export function decodePickEntityRequest(payload: Uint8Array): PickEntityRequest {
  const reader = new ProtocolReader(payload);
  const x = reader.f32();
  const y = reader.f32();
  const includeInactive = reader.bool();
  return { x, y, includeInactive };
}

/** PickEntities's request payload (without the frame header) */
export function encodePickEntitiesRequest(value: PickEntitiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.f32(value.x);
  writer.f32(value.y);
  writer.bool(value.includeInactive);
  writer.u32(value.maxHits);
  return writer.finish();
}

/** Reads PickEntities's request payload; bytes after the last field are ignored */
export function decodePickEntitiesRequest(payload: Uint8Array): PickEntitiesRequest {
  const reader = new ProtocolReader(payload);
  const x = reader.f32();
  const y = reader.f32();
  const includeInactive = reader.bool();
  const maxHits = reader.u32();
  return { x, y, includeInactive, maxHits };
}

/** GetEntityBounds's request payload (without the frame header) */
export function encodeGetEntityBoundsRequest(value: GetEntityBoundsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.entityIds);
  return writer.finish();
}

/** Reads GetEntityBounds's request payload; bytes after the last field are ignored */
export function decodeGetEntityBoundsRequest(payload: Uint8Array): GetEntityBoundsRequest {
  const reader = new ProtocolReader(payload);
  const entityIds = reader.json() as string[];
  return { entityIds };
}

/** CreateScene's request payload (without the frame header) */
export function encodeCreateSceneRequest(value: CreateSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.name);
  return writer.finish();
}

/** Reads CreateScene's request payload; bytes after the last field are ignored */
export function decodeCreateSceneRequest(payload: Uint8Array): CreateSceneRequest {
  const reader = new ProtocolReader(payload);
  const name = reader.string();
  return { name };
}

/** LoadScene's request payload (without the frame header) */
export function encodeLoadSceneRequest(value: LoadSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.sceneJson);
  return writer.finish();
}

/** Reads LoadScene's request payload; bytes after the last field are ignored */
export function decodeLoadSceneRequest(payload: Uint8Array): LoadSceneRequest {
  const reader = new ProtocolReader(payload);
  const sceneJson = reader.string();
  return { sceneJson };
}

/** DeleteScene's request payload (without the frame header) */
export function encodeDeleteSceneRequest(value: DeleteSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.sceneName);
  return writer.finish();
}

/** Reads DeleteScene's request payload; bytes after the last field are ignored */
export function decodeDeleteSceneRequest(payload: Uint8Array): DeleteSceneRequest {
  const reader = new ProtocolReader(payload);
  const sceneName = reader.string();
  return { sceneName };
}

/** OpenScene's request payload (without the frame header) */
export function encodeOpenSceneRequest(value: OpenSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  return writer.finish();
}

/** Reads OpenScene's request payload; bytes after the last field are ignored */
export function decodeOpenSceneRequest(payload: Uint8Array): OpenSceneRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  return { path };
}

/** SaveSceneToFile's request payload (without the frame header) */
export function encodeSaveSceneToFileRequest(value: SaveSceneToFileRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  return writer.finish();
}

/** Reads SaveSceneToFile's request payload; bytes after the last field are ignored */
export function decodeSaveSceneToFileRequest(payload: Uint8Array): SaveSceneToFileRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  return { path };
}

/** NewScene's request payload (without the frame header) */
export function encodeNewSceneRequest(value: NewSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.string(value.name);
  return writer.finish();
}

/** Reads NewScene's request payload; bytes after the last field are ignored */
export function decodeNewSceneRequest(payload: Uint8Array): NewSceneRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const name = reader.string();
  return { path, name };
}

/** CreateEntity's request payload (without the frame header) */
export function encodeCreateEntityRequest(value: CreateEntityRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.name);
  return writer.finish();
}

/** Reads CreateEntity's request payload; bytes after the last field are ignored */
export function decodeCreateEntityRequest(payload: Uint8Array): CreateEntityRequest {
  const reader = new ProtocolReader(payload);
  const name = reader.string();
  return { name };
}

/** DestroyEntity's request payload (without the frame header) */
export function encodeDestroyEntityRequest(value: DestroyEntityRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads DestroyEntity's request payload; bytes after the last field are ignored */
export function decodeDestroyEntityRequest(payload: Uint8Array): DestroyEntityRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** SetEntityTransform's request payload (without the frame header) */
export function encodeSetEntityTransformRequest(value: SetEntityTransformRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writeVec3(writer, value.position);
  writeVec3(writer, value.rotation);
  writeVec3(writer, value.scale);
  return writer.finish();
}

/** Reads SetEntityTransform's request payload; bytes after the last field are ignored */
export function decodeSetEntityTransformRequest(payload: Uint8Array): SetEntityTransformRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const position = readVec3(reader);
  const rotation = readVec3(reader);
  const scale = readVec3(reader);
  return { entityId, position, rotation, scale };
}

/** GetEntityTransform's request payload (without the frame header) */
export function encodeGetEntityTransformRequest(value: GetEntityTransformRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads GetEntityTransform's request payload; bytes after the last field are ignored */
export function decodeGetEntityTransformRequest(payload: Uint8Array): GetEntityTransformRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** CreateEntityEx's request payload (without the frame header) */
export function encodeCreateEntityExRequest(value: CreateEntityExRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.name);
  writer.string(value.parentId);
  writer.i32(value.siblingIndex);
  writer.string(value.preset);
  return writer.finish();
}

/** Reads CreateEntityEx's request payload; bytes after the last field are ignored */
export function decodeCreateEntityExRequest(payload: Uint8Array): CreateEntityExRequest {
  const reader = new ProtocolReader(payload);
  const name = reader.string();
  const parentId = reader.string();
  const siblingIndex = reader.i32();
  const preset = reader.string();
  return { name, parentId, siblingIndex, preset };
}

/** SetEntityParent's request payload (without the frame header) */
export function encodeSetEntityParentRequest(value: SetEntityParentRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.parentId);
  writer.i32(value.siblingIndex);
  writer.bool(value.keepWorldTransform);
  return writer.finish();
}

/** Reads SetEntityParent's request payload; bytes after the last field are ignored */
export function decodeSetEntityParentRequest(payload: Uint8Array): SetEntityParentRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const parentId = reader.string();
  const siblingIndex = reader.i32();
  const keepWorldTransform = reader.bool();
  return { entityId, parentId, siblingIndex, keepWorldTransform };
}

/** SetEntityProperties's request payload (without the frame header) */
export function encodeSetEntityPropertiesRequest(value: SetEntityPropertiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.json(value.properties);
  return writer.finish();
}

/** Reads SetEntityProperties's request payload; bytes after the last field are ignored */
export function decodeSetEntityPropertiesRequest(payload: Uint8Array): SetEntityPropertiesRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const properties = reader.json() as unknown;
  return { entityId, properties };
}

/** DuplicateEntity's request payload (without the frame header) */
export function encodeDuplicateEntityRequest(value: DuplicateEntityRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads DuplicateEntity's request payload; bytes after the last field are ignored */
export function decodeDuplicateEntityRequest(payload: Uint8Array): DuplicateEntityRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** SerializeEntities's request payload (without the frame header) */
export function encodeSerializeEntitiesRequest(value: SerializeEntitiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.ids);
  return writer.finish();
}

/** Reads SerializeEntities's request payload; bytes after the last field are ignored */
export function decodeSerializeEntitiesRequest(payload: Uint8Array): SerializeEntitiesRequest {
  const reader = new ProtocolReader(payload);
  const ids = reader.json() as unknown;
  return { ids };
}

/** InstantiateEntities's request payload (without the frame header) */
export function encodeInstantiateEntitiesRequest(value: InstantiateEntitiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.clipboard);
  writer.string(value.parentId);
  writer.i32(value.siblingIndex);
  writer.bool(value.keepExternalRefs);
  return writer.finish();
}

/** Reads InstantiateEntities's request payload; bytes after the last field are ignored */
export function decodeInstantiateEntitiesRequest(payload: Uint8Array): InstantiateEntitiesRequest {
  const reader = new ProtocolReader(payload);
  const clipboard = reader.string();
  const parentId = reader.string();
  const siblingIndex = reader.i32();
  const keepExternalRefs = reader.bool();
  return { clipboard, parentId, siblingIndex, keepExternalRefs };
}

/** GetEntity's request payload (without the frame header) */
export function encodeGetEntityRequest(value: GetEntityRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads GetEntity's request payload; bytes after the last field are ignored */
export function decodeGetEntityRequest(payload: Uint8Array): GetEntityRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** SetLocalTransform's request payload (without the frame header) */
export function encodeSetLocalTransformRequest(value: SetLocalTransformRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writeVec3(writer, value.position);
  writeQuat(writer, value.rotation);
  writeVec3(writer, value.scale);
  return writer.finish();
}

/** Reads SetLocalTransform's request payload; bytes after the last field are ignored */
export function decodeSetLocalTransformRequest(payload: Uint8Array): SetLocalTransformRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const position = readVec3(reader);
  const rotation = readQuat(reader);
  const scale = readVec3(reader);
  return { entityId, position, rotation, scale };
}

/** CreateScript's request payload (without the frame header) */
export function encodeCreateScriptRequest(value: CreateScriptRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.name);
  return writer.finish();
}

/** Reads CreateScript's request payload; bytes after the last field are ignored */
export function decodeCreateScriptRequest(payload: Uint8Array): CreateScriptRequest {
  const reader = new ProtocolReader(payload);
  const name = reader.string();
  return { name };
}

/** RevertPrefabOverrides's request payload (without the frame header) */
export function encodeRevertPrefabOverridesRequest(value: RevertPrefabOverridesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.json(value.targets);
  return writer.finish();
}

/** Reads RevertPrefabOverrides's request payload; bytes after the last field are ignored */
export function decodeRevertPrefabOverridesRequest(payload: Uint8Array): RevertPrefabOverridesRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const targets = reader.json() as unknown;
  return { entityId, targets };
}

/** ApplyPrefabOverrides's request payload (without the frame header) */
export function encodeApplyPrefabOverridesRequest(value: ApplyPrefabOverridesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.json(value.targets);
  writer.i32(value.level);
  return writer.finish();
}

/** Reads ApplyPrefabOverrides's request payload; bytes after the last field are ignored */
export function decodeApplyPrefabOverridesRequest(payload: Uint8Array): ApplyPrefabOverridesRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const targets = reader.json() as unknown;
  const level = reader.i32();
  return { entityId, targets, level };
}

/** ListAssets's request payload (without the frame header) */
export function encodeListAssetsRequest(value: ListAssetsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.folder);
  writer.bool(value.recursive);
  return writer.finish();
}

/** Reads ListAssets's request payload; bytes after the last field are ignored */
export function decodeListAssetsRequest(payload: Uint8Array): ListAssetsRequest {
  const reader = new ProtocolReader(payload);
  const folder = reader.string();
  const recursive = reader.bool();
  return { folder, recursive };
}

/** GetAssetInfo's request payload (without the frame header) */
export function encodeGetAssetInfoRequest(value: GetAssetInfoRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.uuidOrPath);
  return writer.finish();
}

/** Reads GetAssetInfo's request payload; bytes after the last field are ignored */
export function decodeGetAssetInfoRequest(payload: Uint8Array): GetAssetInfoRequest {
  const reader = new ProtocolReader(payload);
  const uuidOrPath = reader.string();
  return { uuidOrPath };
}

/** SetImportSettings's request payload (without the frame header) */
export function encodeSetImportSettingsRequest(value: SetImportSettingsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.json(value.customData);
  return writer.finish();
}

/** Reads SetImportSettings's request payload; bytes after the last field are ignored */
export function decodeSetImportSettingsRequest(payload: Uint8Array): SetImportSettingsRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const customData = reader.json() as unknown;
  return { path, customData };
}

/** ReadTextAsset's request payload (without the frame header) */
export function encodeReadTextAssetRequest(value: ReadTextAssetRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  return writer.finish();
}

/** Reads ReadTextAsset's request payload; bytes after the last field are ignored */
export function decodeReadTextAssetRequest(payload: Uint8Array): ReadTextAssetRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  return { path };
}

/** WriteTextAsset's request payload (without the frame header) */
export function encodeWriteTextAssetRequest(value: WriteTextAssetRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.string(value.text);
  return writer.finish();
}

/** Reads WriteTextAsset's request payload; bytes after the last field are ignored */
export function decodeWriteTextAssetRequest(payload: Uint8Array): WriteTextAssetRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const text = reader.string();
  return { path, text };
}

/** CreateScriptAsset's request payload (without the frame header) */
export function encodeCreateScriptAssetRequest(value: CreateScriptAssetRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.string(value.className);
  return writer.finish();
}

/** Reads CreateScriptAsset's request payload; bytes after the last field are ignored */
export function decodeCreateScriptAssetRequest(payload: Uint8Array): CreateScriptAssetRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const className = reader.string();
  return { path, className };
}

/** CreateFolder's request payload (without the frame header) */
export function encodeCreateFolderRequest(value: CreateFolderRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  return writer.finish();
}

/** Reads CreateFolder's request payload; bytes after the last field are ignored */
export function decodeCreateFolderRequest(payload: Uint8Array): CreateFolderRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  return { path };
}

/** AddComponent's request payload (without the frame header) */
export function encodeAddComponentRequest(value: AddComponentRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.typeName);
  return writer.finish();
}

/** Reads AddComponent's request payload; bytes after the last field are ignored */
export function decodeAddComponentRequest(payload: Uint8Array): AddComponentRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const typeName = reader.string();
  return { entityId, typeName };
}

/** RemoveComponent's request payload (without the frame header) */
export function encodeRemoveComponentRequest(value: RemoveComponentRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  return writer.finish();
}

/** Reads RemoveComponent's request payload; bytes after the last field are ignored */
export function decodeRemoveComponentRequest(payload: Uint8Array): RemoveComponentRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  return { entityId, componentId };
}

/** SetComponentFields's request payload (without the frame header) */
export function encodeSetComponentFieldsRequest(value: SetComponentFieldsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  writer.json(value.values);
  return writer.finish();
}

/** Reads SetComponentFields's request payload; bytes after the last field are ignored */
export function decodeSetComponentFieldsRequest(payload: Uint8Array): SetComponentFieldsRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  const values = reader.json() as unknown;
  return { entityId, componentId, values };
}

/** GetComponent's request payload (without the frame header) */
export function encodeGetComponentRequest(value: GetComponentRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  return writer.finish();
}

/** Reads GetComponent's request payload; bytes after the last field are ignored */
export function decodeGetComponentRequest(payload: Uint8Array): GetComponentRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  return { entityId, componentId };
}

/** ListStoreEntities's request payload (without the frame header) */
export function encodeListStoreEntitiesRequest(value: ListStoreEntitiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.components);
  writer.u32(value.maxEntities);
  return writer.finish();
}

/** Reads ListStoreEntities's request payload; bytes after the last field are ignored */
export function decodeListStoreEntitiesRequest(payload: Uint8Array): ListStoreEntitiesRequest {
  const reader = new ProtocolReader(payload);
  const components = reader.json() as string[];
  const maxEntities = reader.u32();
  return { components, maxEntities };
}

/** GetStoreEntities's request payload (without the frame header) */
export function encodeGetStoreEntitiesRequest(value: GetStoreEntitiesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.entities);
  return writer.finish();
}

/** Reads GetStoreEntities's request payload; bytes after the last field are ignored */
export function decodeGetStoreEntitiesRequest(payload: Uint8Array): GetStoreEntitiesRequest {
  const reader = new ProtocolReader(payload);
  const entities = reader.json() as string[];
  return { entities };
}

/** SetStoreEntityComponent's request payload (without the frame header) */
export function encodeSetStoreEntityComponentRequest(value: SetStoreEntityComponentRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entity);
  writer.string(value.component);
  writer.json(value.value);
  return writer.finish();
}

/** Reads SetStoreEntityComponent's request payload; bytes after the last field are ignored */
export function decodeSetStoreEntityComponentRequest(payload: Uint8Array): SetStoreEntityComponentRequest {
  const reader = new ProtocolReader(payload);
  const entity = reader.string();
  const component = reader.string();
  const value = reader.json() as unknown;
  return { entity, component, value };
}

/** BakeNavMesh's request payload (without the frame header) */
export function encodeBakeNavMeshRequest(value: BakeNavMeshRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  writer.string(value.path);
  writer.bool(value.overwrite);
  return writer.finish();
}

/** Reads BakeNavMesh's request payload; bytes after the last field are ignored */
export function decodeBakeNavMeshRequest(payload: Uint8Array): BakeNavMeshRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  const path = reader.string();
  const overwrite = reader.bool();
  return { entityId, componentId, path, overwrite };
}

/** GetNavMesh's request payload (without the frame header) */
export function encodeGetNavMeshRequest(value: GetNavMeshRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  writer.u32(value.maxTriangles);
  return writer.finish();
}

/** Reads GetNavMesh's request payload; bytes after the last field are ignored */
export function decodeGetNavMeshRequest(payload: Uint8Array): GetNavMeshRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  const maxTriangles = reader.u32();
  return { entityId, componentId, maxTriangles };
}

/** GetDecisions's request payload (without the frame header) */
export function encodeGetDecisionsRequest(value: GetDecisionsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  return writer.finish();
}

/** Reads GetDecisions's request payload; bytes after the last field are ignored */
export function decodeGetDecisionsRequest(payload: Uint8Array): GetDecisionsRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  return { entityId, componentId };
}

/** GetAnimations's request payload (without the frame header) */
export function encodeGetAnimationsRequest(value: GetAnimationsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  return writer.finish();
}

/** Reads GetAnimations's request payload; bytes after the last field are ignored */
export function decodeGetAnimationsRequest(payload: Uint8Array): GetAnimationsRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  return { entityId, componentId };
}

/** PreviewAnimation's request payload (without the frame header) */
export function encodePreviewAnimationRequest(value: PreviewAnimationRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  writer.string(value.clip);
  writer.f32(value.time);
  return writer.finish();
}

/** Reads PreviewAnimation's request payload; bytes after the last field are ignored */
export function decodePreviewAnimationRequest(payload: Uint8Array): PreviewAnimationRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  const clip = reader.string();
  const time = reader.f32();
  return { entityId, componentId, clip, time };
}

/** GetLuaFields's request payload (without the frame header) */
export function encodeGetLuaFieldsRequest(value: GetLuaFieldsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.componentId);
  return writer.finish();
}

/** Reads GetLuaFields's request payload; bytes after the last field are ignored */
export function decodeGetLuaFieldsRequest(payload: Uint8Array): GetLuaFieldsRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const componentId = reader.string();
  return { entityId, componentId };
}

/** SetProjectSettings's request payload (without the frame header) */
export function encodeSetProjectSettingsRequest(value: SetProjectSettingsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.settings);
  return writer.finish();
}

/** Reads SetProjectSettings's request payload; bytes after the last field are ignored */
export function decodeSetProjectSettingsRequest(payload: Uint8Array): SetProjectSettingsRequest {
  const reader = new ProtocolReader(payload);
  const settings = reader.json() as unknown;
  return { settings };
}

/** SetStartupScene's request payload (without the frame header) */
export function encodeSetStartupSceneRequest(value: SetStartupSceneRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  return writer.finish();
}

/** Reads SetStartupScene's request payload; bytes after the last field are ignored */
export function decodeSetStartupSceneRequest(payload: Uint8Array): SetStartupSceneRequest {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  return { path };
}

/** SetBuildTargets's request payload (without the frame header) */
export function encodeSetBuildTargetsRequest(value: SetBuildTargetsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.targets);
  return writer.finish();
}

/** Reads SetBuildTargets's request payload; bytes after the last field are ignored */
export function decodeSetBuildTargetsRequest(payload: Uint8Array): SetBuildTargetsRequest {
  const reader = new ProtocolReader(payload);
  const targets = reader.json() as unknown;
  return { targets };
}

/** SetBuildSettings's request payload (without the frame header) */
export function encodeSetBuildSettingsRequest(value: SetBuildSettingsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.settings);
  return writer.finish();
}

/** Reads SetBuildSettings's request payload; bytes after the last field are ignored */
export function decodeSetBuildSettingsRequest(payload: Uint8Array): SetBuildSettingsRequest {
  const reader = new ProtocolReader(payload);
  const settings = reader.json() as unknown;
  return { settings };
}

/** InvokeMenuItem's request payload (without the frame header) */
export function encodeInvokeMenuItemRequest(value: InvokeMenuItemRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.itemId);
  writer.json(value.selection);
  writer.json(value.params);
  writer.u32(value.uiRevision);
  return writer.finish();
}

/** Reads InvokeMenuItem's request payload; bytes after the last field are ignored */
export function decodeInvokeMenuItemRequest(payload: Uint8Array): InvokeMenuItemRequest {
  const reader = new ProtocolReader(payload);
  const itemId = reader.string();
  const selection = reader.json() as unknown;
  const params = reader.json() as unknown;
  const uiRevision = reader.u32();
  return { itemId, selection, params, uiRevision };
}

/** InvokeInspectorAction's request payload (without the frame header) */
export function encodeInvokeInspectorActionRequest(value: InvokeInspectorActionRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.componentId);
  writer.string(value.actionId);
  writer.json(value.params);
  writer.u32(value.uiRevision);
  return writer.finish();
}

/** Reads InvokeInspectorAction's request payload; bytes after the last field are ignored */
export function decodeInvokeInspectorActionRequest(payload: Uint8Array): InvokeInspectorActionRequest {
  const reader = new ProtocolReader(payload);
  const componentId = reader.string();
  const actionId = reader.string();
  const params = reader.json() as unknown;
  const uiRevision = reader.u32();
  return { componentId, actionId, params, uiRevision };
}

/** BeginEditGroup's request payload (without the frame header) */
export function encodeBeginEditGroupRequest(value: BeginEditGroupRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.label);
  return writer.finish();
}

/** Reads BeginEditGroup's request payload; bytes after the last field are ignored */
export function decodeBeginEditGroupRequest(payload: Uint8Array): BeginEditGroupRequest {
  const reader = new ProtocolReader(payload);
  const label = reader.string();
  return { label };
}

/** WritePlaySnapshot's request payload (without the frame header) */
export function encodeWritePlaySnapshotRequest(value: WritePlaySnapshotRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.scenePath);
  return writer.finish();
}

/** Reads WritePlaySnapshot's request payload; bytes after the last field are ignored */
export function decodeWritePlaySnapshotRequest(payload: Uint8Array): WritePlaySnapshotRequest {
  const reader = new ProtocolReader(payload);
  const scenePath = reader.string();
  return { scenePath };
}

/** SetPaused's request payload (without the frame header) */
export function encodeSetPausedRequest(value: SetPausedRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.bool(value.paused);
  return writer.finish();
}

/** Reads SetPaused's request payload; bytes after the last field are ignored */
export function decodeSetPausedRequest(payload: Uint8Array): SetPausedRequest {
  const reader = new ProtocolReader(payload);
  const paused = reader.bool();
  return { paused };
}

/** Step's request payload (without the frame header) */
export function encodeStepRequest(value: StepRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.frames);
  return writer.finish();
}

/** Reads Step's request payload; bytes after the last field are ignored */
export function decodeStepRequest(payload: Uint8Array): StepRequest {
  const reader = new ProtocolReader(payload);
  const frames = reader.u32();
  return { frames };
}

/** SendInput's request payload (without the frame header) */
export function encodeSendInputRequest(value: SendInputRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.events);
  return writer.finish();
}

/** Reads SendInput's request payload; bytes after the last field are ignored */
export function decodeSendInputRequest(payload: Uint8Array): SendInputRequest {
  const reader = new ProtocolReader(payload);
  const events = reader.json() as InputEvent[];
  return { events };
}

/** SetEditorViewOptions's request payload (without the frame header) */
export function encodeSetEditorViewOptionsRequest(value: SetEditorViewOptionsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.bool(value.wireframe);
  writer.bool(value.ui);
  writer.u32(value.uiWidth);
  writer.u32(value.uiHeight);
  return writer.finish();
}

/** Reads SetEditorViewOptions's request payload; bytes after the last field are ignored */
export function decodeSetEditorViewOptionsRequest(payload: Uint8Array): SetEditorViewOptionsRequest {
  const reader = new ProtocolReader(payload);
  const wireframe = reader.bool();
  const ui = reader.bool();
  const uiWidth = reader.u32();
  const uiHeight = reader.u32();
  return { wireframe, ui, uiWidth, uiHeight };
}

/** CheckLuaSyntax's request payload (without the frame header) */
export function encodeCheckLuaSyntaxRequest(value: CheckLuaSyntaxRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.text);
  writer.string(value.chunkName);
  return writer.finish();
}

/** Reads CheckLuaSyntax's request payload; bytes after the last field are ignored */
export function decodeCheckLuaSyntaxRequest(payload: Uint8Array): CheckLuaSyntaxRequest {
  const reader = new ProtocolReader(payload);
  const text = reader.string();
  const chunkName = reader.string();
  return { text, chunkName };
}

/** GetAssetPreview's request payload (without the frame header) */
export function encodeGetAssetPreviewRequest(value: GetAssetPreviewRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.uuidOrPath);
  writer.u32(value.maxSize);
  return writer.finish();
}

/** Reads GetAssetPreview's request payload; bytes after the last field are ignored */
export function decodeGetAssetPreviewRequest(payload: Uint8Array): GetAssetPreviewRequest {
  const reader = new ProtocolReader(payload);
  const uuidOrPath = reader.string();
  const maxSize = reader.u32();
  return { uuidOrPath, maxSize };
}

/** CreatePrefab's request payload (without the frame header) */
export function encodeCreatePrefabRequest(value: CreatePrefabRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.string(value.path);
  writer.bool(value.overwrite);
  return writer.finish();
}

/** Reads CreatePrefab's request payload; bytes after the last field are ignored */
export function decodeCreatePrefabRequest(payload: Uint8Array): CreatePrefabRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const path = reader.string();
  const overwrite = reader.bool();
  return { entityId, path, overwrite };
}

/** InstantiatePrefab's request payload (without the frame header) */
export function encodeInstantiatePrefabRequest(value: InstantiatePrefabRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.uuidOrPath);
  writer.string(value.parentId);
  writer.i32(value.siblingIndex);
  writer.bool(value.hasPosition);
  writeVec3(writer, value.position);
  return writer.finish();
}

/** Reads InstantiatePrefab's request payload; bytes after the last field are ignored */
export function decodeInstantiatePrefabRequest(payload: Uint8Array): InstantiatePrefabRequest {
  const reader = new ProtocolReader(payload);
  const uuidOrPath = reader.string();
  const parentId = reader.string();
  const siblingIndex = reader.i32();
  const hasPosition = reader.bool();
  const position = readVec3(reader);
  return { uuidOrPath, parentId, siblingIndex, hasPosition, position };
}

/** ApplyPrefab's request payload (without the frame header) */
export function encodeApplyPrefabRequest(value: ApplyPrefabRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads ApplyPrefab's request payload; bytes after the last field are ignored */
export function decodeApplyPrefabRequest(payload: Uint8Array): ApplyPrefabRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** UnpackPrefab's request payload (without the frame header) */
export function encodeUnpackPrefabRequest(value: UnpackPrefabRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writer.bool(value.completely);
  return writer.finish();
}

/** Reads UnpackPrefab's request payload; bytes after the last field are ignored */
export function decodeUnpackPrefabRequest(payload: Uint8Array): UnpackPrefabRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const completely = reader.remaining > 0 ? reader.bool() : false;
  return { entityId, completely };
}

/** SetPhysicsBackend's request payload (without the frame header) */
export function encodeSetPhysicsBackendRequest(value: SetPhysicsBackendRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.backend);
  return writer.finish();
}

/** Reads SetPhysicsBackend's request payload; bytes after the last field are ignored */
export function decodeSetPhysicsBackendRequest(payload: Uint8Array): SetPhysicsBackendRequest {
  const reader = new ProtocolReader(payload);
  const backend = reader.string();
  return { backend };
}

/** SetNetworkSettings's request payload (without the frame header) */
export function encodeSetNetworkSettingsRequest(value: SetNetworkSettingsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.preset);
  writer.json(value.settings);
  return writer.finish();
}

/** Reads SetNetworkSettings's request payload; bytes after the last field are ignored */
export function decodeSetNetworkSettingsRequest(payload: Uint8Array): SetNetworkSettingsRequest {
  const reader = new ProtocolReader(payload);
  const preset = reader.string();
  const settings = reader.json() as unknown;
  return { preset, settings };
}

/** GetNetworkValidation's request payload (without the frame header) */
export function encodeGetNetworkValidationRequest(value: GetNetworkValidationRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.preset);
  return writer.finish();
}

/** Reads GetNetworkValidation's request payload; bytes after the last field are ignored */
export function decodeGetNetworkValidationRequest(payload: Uint8Array): GetNetworkValidationRequest {
  const reader = new ProtocolReader(payload);
  const preset = reader.string();
  return { preset };
}

/** MoveAsset's request payload (without the frame header) */
export function encodeMoveAssetRequest(value: MoveAssetRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.moves);
  return writer.finish();
}

/** Reads MoveAsset's request payload; bytes after the last field are ignored */
export function decodeMoveAssetRequest(payload: Uint8Array): MoveAssetRequest {
  const reader = new ProtocolReader(payload);
  const moves = reader.json() as AssetMove[];
  return { moves };
}

/** OpenPrefabStage's request payload (without the frame header) */
export function encodeOpenPrefabStageRequest(value: OpenPrefabStageRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.uuidOrPath);
  writer.string(value.mode);
  writer.string(value.anchorEntityId);
  return writer.finish();
}

/** Reads OpenPrefabStage's request payload; bytes after the last field are ignored */
export function decodeOpenPrefabStageRequest(payload: Uint8Array): OpenPrefabStageRequest {
  const reader = new ProtocolReader(payload);
  const uuidOrPath = reader.string();
  const mode = reader.string();
  const anchorEntityId = reader.string();
  return { uuidOrPath, mode, anchorEntityId };
}

/** SetPrefabStageMode's request payload (without the frame header) */
export function encodeSetPrefabStageModeRequest(value: SetPrefabStageModeRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.mode);
  return writer.finish();
}

/** Reads SetPrefabStageMode's request payload; bytes after the last field are ignored */
export function decodeSetPrefabStageModeRequest(payload: Uint8Array): SetPrefabStageModeRequest {
  const reader = new ProtocolReader(payload);
  const mode = reader.string();
  return { mode };
}

/** ClosePrefabStage's request payload (without the frame header) */
export function encodeClosePrefabStageRequest(value: ClosePrefabStageRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.bool(value.discard);
  return writer.finish();
}

/** Reads ClosePrefabStage's request payload; bytes after the last field are ignored */
export function decodeClosePrefabStageRequest(payload: Uint8Array): ClosePrefabStageRequest {
  const reader = new ProtocolReader(payload);
  const discard = reader.bool();
  return { discard };
}

/** GetPrefabOverrides's request payload (without the frame header) */
export function encodeGetPrefabOverridesRequest(value: GetPrefabOverridesRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads GetPrefabOverrides's request payload; bytes after the last field are ignored */
export function decodeGetPrefabOverridesRequest(payload: Uint8Array): GetPrefabOverridesRequest {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** GetEngineStats's request payload (without the frame header) */
export function encodeGetEngineStatsRequest(value: GetEngineStatsRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.sinceFrame);
  return writer.finish();
}

/** Reads GetEngineStats's request payload; bytes after the last field are ignored */
export function decodeGetEngineStatsRequest(payload: Uint8Array): GetEngineStatsRequest {
  const reader = new ProtocolReader(payload);
  const sinceFrame = reader.u32();
  return { sinceFrame };
}

/** StartProfile's request payload (without the frame header) */
export function encodeStartProfileRequest(value: StartProfileRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.options);
  return writer.finish();
}

/** Reads StartProfile's request payload; bytes after the last field are ignored */
export function decodeStartProfileRequest(payload: Uint8Array): StartProfileRequest {
  const reader = new ProtocolReader(payload);
  const options = reader.json() as ProfileOptions;
  return { options };
}

/** GetProfile's request payload (without the frame header) */
export function encodeGetProfileRequest(value: GetProfileRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.id);
  writer.u32(value.offset);
  writer.u32(value.maxBytes);
  return writer.finish();
}

/** Reads GetProfile's request payload; bytes after the last field are ignored */
export function decodeGetProfileRequest(payload: Uint8Array): GetProfileRequest {
  const reader = new ProtocolReader(payload);
  const id = reader.u32();
  const offset = reader.u32();
  const maxBytes = reader.u32();
  return { id, offset, maxBytes };
}

/** GetShaderInfo's request payload (without the frame header) */
export function encodeGetShaderInfoRequest(value: GetShaderInfoRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.uuidOrPath);
  return writer.finish();
}

/** Reads GetShaderInfo's request payload; bytes after the last field are ignored */
export function decodeGetShaderInfoRequest(payload: Uint8Array): GetShaderInfoRequest {
  const reader = new ProtocolReader(payload);
  const uuidOrPath = reader.string();
  return { uuidOrPath };
}

/** BuildDoctor's request payload (without the frame header) */
export function encodeBuildDoctorRequest(value: BuildDoctorRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.target);
  return writer.finish();
}

/** Reads BuildDoctor's request payload; bytes after the last field are ignored */
export function decodeBuildDoctorRequest(payload: Uint8Array): BuildDoctorRequest {
  const reader = new ProtocolReader(payload);
  const target = reader.string();
  return { target };
}

/** BuildStart's request payload (without the frame header) */
export function encodeBuildStartRequest(value: BuildStartRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.target);
  writer.string(value.config);
  writer.string(value.archive);
  writer.bool(value.serve);
  return writer.finish();
}

/** Reads BuildStart's request payload; bytes after the last field are ignored */
export function decodeBuildStartRequest(payload: Uint8Array): BuildStartRequest {
  const reader = new ProtocolReader(payload);
  const target = reader.string();
  const config = reader.string();
  const archive = reader.string();
  const serve = reader.bool();
  return { target, config, archive, serve };
}

/** BuildArtifact's request payload (without the frame header) */
export function encodeBuildArtifactRequest(value: BuildArtifactRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.buildId);
  writer.u32(value.offset);
  writer.u32(value.maxBytes);
  return writer.finish();
}

/** Reads BuildArtifact's request payload; bytes after the last field are ignored */
export function decodeBuildArtifactRequest(payload: Uint8Array): BuildArtifactRequest {
  const reader = new ProtocolReader(payload);
  const buildId = reader.u32();
  const offset = reader.u32();
  const maxBytes = reader.u32();
  return { buildId, offset, maxBytes };
}

/** BuildDelete's request payload (without the frame header) */
export function encodeBuildDeleteRequest(value: BuildDeleteRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.ids);
  return writer.finish();
}

/** Reads BuildDelete's request payload; bytes after the last field are ignored */
export function decodeBuildDeleteRequest(payload: Uint8Array): BuildDeleteRequest {
  const reader = new ProtocolReader(payload);
  const ids = reader.json() as string[];
  return { ids };
}

/** PortOpen's request payload (without the frame header) */
export function encodePortOpenRequest(value: PortOpenRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.target);
  return writer.finish();
}

/** Reads PortOpen's request payload; bytes after the last field are ignored */
export function decodePortOpenRequest(payload: Uint8Array): PortOpenRequest {
  const reader = new ProtocolReader(payload);
  const target = reader.remaining > 0 ? reader.string() : "";
  return { target };
}

/** PortData's request payload (without the frame header) */
export function encodePortDataRequest(value: PortDataRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.stream);
  writer.u32(value.maxBytes);
  writer.bytes(value.data);
  return writer.finish();
}

/** Reads PortData's request payload; bytes after the last field are ignored */
export function decodePortDataRequest(payload: Uint8Array): PortDataRequest {
  const reader = new ProtocolReader(payload);
  const stream = reader.u32();
  const maxBytes = reader.u32();
  const data = reader.rest();
  return { stream, maxBytes, data };
}

/** PortClose's request payload (without the frame header) */
export function encodePortCloseRequest(value: PortCloseRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.stream);
  return writer.finish();
}

/** Reads PortClose's request payload; bytes after the last field are ignored */
export function decodePortCloseRequest(payload: Uint8Array): PortCloseRequest {
  const reader = new ProtocolReader(payload);
  const stream = reader.u32();
  return { stream };
}

/** PluginStoreStart's request payload (without the frame header) */
export function encodePluginStoreStartRequest(value: PluginStoreStartRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.action);
  writer.string(value.name);
  writer.string(value.version);
  return writer.finish();
}

/** Reads PluginStoreStart's request payload; bytes after the last field are ignored */
export function decodePluginStoreStartRequest(payload: Uint8Array): PluginStoreStartRequest {
  const reader = new ProtocolReader(payload);
  const action = reader.string();
  const name = reader.string();
  const version = reader.string();
  return { action, name, version };
}

/** RemotePlayStart's request payload (without the frame header) */
export function encodeRemotePlayStartRequest(value: RemotePlayStartRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.scenePath);
  writer.string(value.codec);
  writer.u32(value.width);
  writer.u32(value.height);
  writer.u32(value.fps);
  writer.u32(value.bitrateKbps);
  return writer.finish();
}

/** Reads RemotePlayStart's request payload; bytes after the last field are ignored */
export function decodeRemotePlayStartRequest(payload: Uint8Array): RemotePlayStartRequest {
  const reader = new ProtocolReader(payload);
  const scenePath = reader.string();
  const codec = reader.string();
  const width = reader.u32();
  const height = reader.u32();
  const fps = reader.u32();
  const bitrateKbps = reader.u32();
  return { scenePath, codec, width, height, fps, bitrateKbps };
}

/** GetBuildState's request payload (without the frame header) */
export function encodeGetBuildStateRequest(value: GetBuildStateRequest): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.afterSeq);
  return writer.finish();
}

/** Reads GetBuildState's request payload; bytes after the last field are ignored */
export function decodeGetBuildStateRequest(payload: Uint8Array): GetBuildStateRequest {
  const reader = new ProtocolReader(payload);
  const afterSeq = reader.u32();
  return { afterSeq };
}

/** Ok's (empty) payload */
export function encodeOkResponse(_value: OkResponse): Uint8Array {
  const writer = new ProtocolWriter();
  return writer.finish();
}

/** Ok has no fields */
export function decodeOkResponse(_payload: Uint8Array): OkResponse {
  return {};
}

/** Error's payload: the message's raw UTF-8 bytes */
export function encodeErrorResponse(value: ErrorResponse): Uint8Array {
  return textEncoder.encode(value.message);
}

/** Error's message: the whole payload as UTF-8 */
export function decodeErrorResponse(payload: Uint8Array): ErrorResponse {
  return { message: textDecoder.decode(payload) };
}

/** FrameData's payload (without the frame header) */
export function encodeFrameDataResponse(value: FrameDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.width);
  writer.u32(value.height);
  writer.bytes(value.pixels);
  return writer.finish();
}

/** Reads FrameData's payload; bytes after the last field are ignored */
export function decodeFrameDataResponse(payload: Uint8Array): FrameDataResponse {
  const reader = new ProtocolReader(payload);
  const width = reader.u32();
  const height = reader.u32();
  const pixels = reader.rest();
  return { width, height, pixels };
}

/** AudioSamples's payload (without the frame header) */
export function encodeAudioSamplesResponse(value: AudioSamplesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.sampleRate);
  writer.u32(value.channels);
  writer.string(value.sampleFormat);
  writer.u32(value.frameCount);
  writer.u32(value.droppedFrames);
  writer.bytes(value.samples);
  return writer.finish();
}

/** Reads AudioSamples's payload; bytes after the last field are ignored */
export function decodeAudioSamplesResponse(payload: Uint8Array): AudioSamplesResponse {
  const reader = new ProtocolReader(payload);
  const sampleRate = reader.u32();
  const channels = reader.u32();
  const sampleFormat = reader.string();
  const frameCount = reader.u32();
  const droppedFrames = reader.u32();
  const samples = reader.rest();
  return { sampleRate, channels, sampleFormat, frameCount, droppedFrames, samples };
}

/** ServerInfo's payload (without the frame header) */
export function encodeServerInfoResponse(value: ServerInfoResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.protocolVersion);
  writer.string(value.engineVersion);
  writer.json(value.capabilities);
  writer.bool(value.projectLoaded);
  writer.bool(value.readOnly);
  writer.string(value.user);
  writer.string(value.role);
  return writer.finish();
}

/** Reads ServerInfo's payload; bytes after the last field are ignored */
export function decodeServerInfoResponse(payload: Uint8Array): ServerInfoResponse {
  const reader = new ProtocolReader(payload);
  const protocolVersion = reader.string();
  const engineVersion = reader.string();
  const capabilities = reader.json() as string[];
  const projectLoaded = reader.bool();
  const readOnly = reader.remaining > 0 ? reader.bool() : false;
  const user = reader.remaining > 0 ? reader.string() : "";
  const role = reader.remaining > 0 ? reader.string() : "";
  return { protocolVersion, engineVersion, capabilities, projectLoaded, readOnly, user, role };
}

/** Events's payload (without the frame header) */
export function encodeEventsResponse(value: EventsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.epoch);
  writer.u32(value.nextSeq);
  writer.u32(value.dropped);
  writer.json(value.events);
  return writer.finish();
}

/** Reads Events's payload; bytes after the last field are ignored */
export function decodeEventsResponse(payload: Uint8Array): EventsResponse {
  const reader = new ProtocolReader(payload);
  const epoch = reader.u32();
  const nextSeq = reader.u32();
  const dropped = reader.u32();
  const events = reader.json() as EditorEvent[];
  return { epoch, nextSeq, dropped, events };
}

/** FrameUpdate's payload (without the frame header) */
export function encodeFrameUpdateResponse(value: FrameUpdateResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.revision);
  writer.bool(value.modified);
  writer.u32(value.width);
  writer.u32(value.height);
  writer.bytes(value.pixels);
  return writer.finish();
}

/** Reads FrameUpdate's payload; bytes after the last field are ignored */
export function decodeFrameUpdateResponse(payload: Uint8Array): FrameUpdateResponse {
  const reader = new ProtocolReader(payload);
  const revision = reader.u32();
  const modified = reader.bool();
  const width = reader.u32();
  const height = reader.u32();
  const pixels = reader.rest();
  return { revision, modified, width, height, pixels };
}

/** CameraPosition's payload (without the frame header) */
export function encodeCameraPositionResponse(value: CameraPositionResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.f32(value.x);
  writer.f32(value.y);
  writer.f32(value.z);
  return writer.finish();
}

/** Reads CameraPosition's payload; bytes after the last field are ignored */
export function decodeCameraPositionResponse(payload: Uint8Array): CameraPositionResponse {
  const reader = new ProtocolReader(payload);
  const x = reader.f32();
  const y = reader.f32();
  const z = reader.f32();
  return { x, y, z };
}

/** EditorCamera's payload (without the frame header) */
export function encodeEditorCameraResponse(value: EditorCameraResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writeVec3(writer, value.position);
  writeQuat(writer, value.rotation);
  writer.f32(value.fovY);
  writer.bool(value.orthographic);
  writer.f32(value.orthoSize);
  writer.f32(value.nearPlane);
  writer.f32(value.farPlane);
  writer.mat4(value.view);
  writer.mat4(value.projection);
  return writer.finish();
}

/** Reads EditorCamera's payload; bytes after the last field are ignored */
export function decodeEditorCameraResponse(payload: Uint8Array): EditorCameraResponse {
  const reader = new ProtocolReader(payload);
  const position = readVec3(reader);
  const rotation = readQuat(reader);
  const fovY = reader.f32();
  const orthographic = reader.bool();
  const orthoSize = reader.f32();
  const nearPlane = reader.f32();
  const farPlane = reader.f32();
  const view = reader.mat4();
  const projection = reader.mat4();
  return { position, rotation, fovY, orthographic, orthoSize, nearPlane, farPlane, view, projection };
}

/** PickResult's payload (without the frame header) */
export function encodePickResultResponse(value: PickResultResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  writeVec3(writer, value.point);
  writer.f32(value.distance);
  writeVec3(writer, value.normal);
  return writer.finish();
}

/** Reads PickResult's payload; bytes after the last field are ignored */
export function decodePickResultResponse(payload: Uint8Array): PickResultResponse {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  const point = readVec3(reader);
  const distance = reader.f32();
  const normal = reader.remaining > 0 ? readVec3(reader) : { x: 0, y: 0, z: 0 };
  return { entityId, point, distance, normal };
}

/** PickResults's payload (without the frame header) */
export function encodePickResultsResponse(value: PickResultsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.hits);
  return writer.finish();
}

/** Reads PickResults's payload; bytes after the last field are ignored */
export function decodePickResultsResponse(payload: Uint8Array): PickResultsResponse {
  const reader = new ProtocolReader(payload);
  const hits = reader.json() as PickHitInfo[];
  return { hits };
}

/** Bounds's payload (without the frame header) */
export function encodeBoundsResponse(value: BoundsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.bounds);
  return writer.finish();
}

/** Reads Bounds's payload; bytes after the last field are ignored */
export function decodeBoundsResponse(payload: Uint8Array): BoundsResponse {
  const reader = new ProtocolReader(payload);
  const bounds = reader.json() as EntityBounds[];
  return { bounds };
}

/** SceneData's payload (without the frame header) */
export function encodeSceneDataResponse(value: SceneDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.sceneJson);
  return writer.finish();
}

/** Reads SceneData's payload; bytes after the last field are ignored */
export function decodeSceneDataResponse(payload: Uint8Array): SceneDataResponse {
  const reader = new ProtocolReader(payload);
  const sceneJson = reader.string();
  return { sceneJson };
}

/** SceneInfo's payload (without the frame header) */
export function encodeSceneInfoResponse(value: SceneInfoResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.string(value.name);
  writer.string(value.uuid);
  writer.u32(value.revision);
  writer.u32(value.savedRevision);
  return writer.finish();
}

/** Reads SceneInfo's payload; bytes after the last field are ignored */
export function decodeSceneInfoResponse(payload: Uint8Array): SceneInfoResponse {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const name = reader.string();
  const uuid = reader.string();
  const revision = reader.u32();
  const savedRevision = reader.u32();
  return { path, name, uuid, revision, savedRevision };
}

/** Hierarchy's payload (without the frame header) */
export function encodeHierarchyResponse(value: HierarchyResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.revision);
  writer.json(value.nodes);
  return writer.finish();
}

/** Reads Hierarchy's payload; bytes after the last field are ignored */
export function decodeHierarchyResponse(payload: Uint8Array): HierarchyResponse {
  const reader = new ProtocolReader(payload);
  const revision = reader.u32();
  const nodes = reader.json() as HierarchyNode[];
  return { revision, nodes };
}

/** EntityCreated's payload (without the frame header) */
export function encodeEntityCreatedResponse(value: EntityCreatedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.entityId);
  return writer.finish();
}

/** Reads EntityCreated's payload; bytes after the last field are ignored */
export function decodeEntityCreatedResponse(payload: Uint8Array): EntityCreatedResponse {
  const reader = new ProtocolReader(payload);
  const entityId = reader.string();
  return { entityId };
}

/** EntityTransform's payload (without the frame header) */
export function encodeEntityTransformResponse(value: EntityTransformResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writeVec3(writer, value.position);
  writeVec3(writer, value.rotation);
  writeVec3(writer, value.scale);
  return writer.finish();
}

/** Reads EntityTransform's payload; bytes after the last field are ignored */
export function decodeEntityTransformResponse(payload: Uint8Array): EntityTransformResponse {
  const reader = new ProtocolReader(payload);
  const position = readVec3(reader);
  const rotation = readVec3(reader);
  const scale = readVec3(reader);
  return { position, rotation, scale };
}

/** EntityList's payload (without the frame header) */
export function encodeEntityListResponse(value: EntityListResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.entities.length);
  for (const element of value.entities) { writeEntityInfo(writer, element); }
  return writer.finish();
}

/** Reads EntityList's payload; bytes after the last field are ignored */
export function decodeEntityListResponse(payload: Uint8Array): EntityListResponse {
  const reader = new ProtocolReader(payload);
  const count = reader.u32();
  const entities = readArray(reader, count, readEntityInfo);
  return { count, entities };
}

/** SerializedEntities's payload (without the frame header) */
export function encodeSerializedEntitiesResponse(value: SerializedEntitiesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.clipboard);
  return writer.finish();
}

/** Reads SerializedEntities's payload; bytes after the last field are ignored */
export function decodeSerializedEntitiesResponse(payload: Uint8Array): SerializedEntitiesResponse {
  const reader = new ProtocolReader(payload);
  const clipboard = reader.json() as ClipboardPayload;
  return { clipboard };
}

/** EntitiesCreated's payload (without the frame header) */
export function encodeEntitiesCreatedResponse(value: EntitiesCreatedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.ids);
  return writer.finish();
}

/** Reads EntitiesCreated's payload; bytes after the last field are ignored */
export function decodeEntitiesCreatedResponse(payload: Uint8Array): EntitiesCreatedResponse {
  const reader = new ProtocolReader(payload);
  const ids = reader.json() as string[];
  return { ids };
}

/** EntityData's payload (without the frame header) */
export function encodeEntityDataResponse(value: EntityDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.entity);
  writer.mat4(value.worldMatrix);
  return writer.finish();
}

/** Reads EntityData's payload; bytes after the last field are ignored */
export function decodeEntityDataResponse(payload: Uint8Array): EntityDataResponse {
  const reader = new ProtocolReader(payload);
  const entity = reader.json() as EntityDetails;
  const worldMatrix = reader.mat4();
  return { entity, worldMatrix };
}

/** ScriptData's payload (without the frame header) */
export function encodeScriptDataResponse(value: ScriptDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.scriptTemplate);
  return writer.finish();
}

/** Reads ScriptData's payload; bytes after the last field are ignored */
export function decodeScriptDataResponse(payload: Uint8Array): ScriptDataResponse {
  const reader = new ProtocolReader(payload);
  const scriptTemplate = reader.string();
  return { scriptTemplate };
}

/** AssetList's payload (without the frame header) */
export function encodeAssetListResponse(value: AssetListResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.folders);
  writer.json(value.assets);
  return writer.finish();
}

/** Reads AssetList's payload; bytes after the last field are ignored */
export function decodeAssetListResponse(payload: Uint8Array): AssetListResponse {
  const reader = new ProtocolReader(payload);
  const folders = reader.json() as string[];
  const assets = reader.json() as AssetInfo[];
  return { folders, assets };
}

/** AssetDetail's payload (without the frame header) */
export function encodeAssetDetailResponse(value: AssetDetailResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads AssetDetail's payload; bytes after the last field are ignored */
export function decodeAssetDetailResponse(payload: Uint8Array): AssetDetailResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as AssetDetails;
  return { info };
}

/** TextData's payload (without the frame header) */
export function encodeTextDataResponse(value: TextDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.text);
  return writer.finish();
}

/** Reads TextData's payload; bytes after the last field are ignored */
export function decodeTextDataResponse(payload: Uint8Array): TextDataResponse {
  const reader = new ProtocolReader(payload);
  const text = reader.string();
  return { text };
}

/** AssetCreated's payload (without the frame header) */
export function encodeAssetCreatedResponse(value: AssetCreatedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.path);
  writer.string(value.uuid);
  return writer.finish();
}

/** Reads AssetCreated's payload; bytes after the last field are ignored */
export function decodeAssetCreatedResponse(payload: Uint8Array): AssetCreatedResponse {
  const reader = new ProtocolReader(payload);
  const path = reader.string();
  const uuid = reader.string();
  return { path, uuid };
}

/** EngineHealth's payload (without the frame header) */
export function encodeEngineHealthResponse(value: EngineHealthResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.bool(value.healthy);
  writer.u32(value.subsystems.length);
  for (const element of value.subsystems) { writeSubsystemStatus(writer, element); }
  return writer.finish();
}

/** Reads EngineHealth's payload; bytes after the last field are ignored */
export function decodeEngineHealthResponse(payload: Uint8Array): EngineHealthResponse {
  const reader = new ProtocolReader(payload);
  const healthy = reader.bool();
  const count = reader.u32();
  const subsystems = readArray(reader, count, readSubsystemStatus);
  return { healthy, count, subsystems };
}

/** ComponentTypes's payload (without the frame header) */
export function encodeComponentTypesResponse(value: ComponentTypesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.types);
  return writer.finish();
}

/** Reads ComponentTypes's payload; bytes after the last field are ignored */
export function decodeComponentTypesResponse(payload: Uint8Array): ComponentTypesResponse {
  const reader = new ProtocolReader(payload);
  const types = reader.json() as ComponentSchema[];
  return { types };
}

/** ComponentAdded's payload (without the frame header) */
export function encodeComponentAddedResponse(value: ComponentAddedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.componentId);
  writer.json(value.values);
  return writer.finish();
}

/** Reads ComponentAdded's payload; bytes after the last field are ignored */
export function decodeComponentAddedResponse(payload: Uint8Array): ComponentAddedResponse {
  const reader = new ProtocolReader(payload);
  const componentId = reader.string();
  const values = reader.json() as unknown;
  return { componentId, values };
}

/** ComponentData's payload (without the frame header) */
export function encodeComponentDataResponse(value: ComponentDataResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.values);
  return writer.finish();
}

/** Reads ComponentData's payload; bytes after the last field are ignored */
export function decodeComponentDataResponse(payload: Uint8Array): ComponentDataResponse {
  const reader = new ProtocolReader(payload);
  const values = reader.json() as unknown;
  return { values };
}

/** EntityComponentTypes's payload (without the frame header) */
export function encodeEntityComponentTypesResponse(value: EntityComponentTypesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads EntityComponentTypes's payload; bytes after the last field are ignored */
export function decodeEntityComponentTypesResponse(payload: Uint8Array): EntityComponentTypesResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as EntityComponentTypesInfo;
  return { info };
}

/** StoreEntityList's payload (without the frame header) */
export function encodeStoreEntityListResponse(value: StoreEntityListResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.list);
  return writer.finish();
}

/** Reads StoreEntityList's payload; bytes after the last field are ignored */
export function decodeStoreEntityListResponse(payload: Uint8Array): StoreEntityListResponse {
  const reader = new ProtocolReader(payload);
  const list = reader.json() as StoreEntityListInfo;
  return { list };
}

/** StoreEntities's payload (without the frame header) */
export function encodeStoreEntitiesResponse(value: StoreEntitiesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.entities);
  return writer.finish();
}

/** Reads StoreEntities's payload; bytes after the last field are ignored */
export function decodeStoreEntitiesResponse(payload: Uint8Array): StoreEntitiesResponse {
  const reader = new ProtocolReader(payload);
  const entities = reader.json() as StoreEntityInfo[];
  return { entities };
}

/** NavMesh's payload (without the frame header) */
export function encodeNavMeshResponse(value: NavMeshResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  writer.bytes(value.triangles);
  return writer.finish();
}

/** Reads NavMesh's payload; bytes after the last field are ignored */
export function decodeNavMeshResponse(payload: Uint8Array): NavMeshResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as NavMeshInfo;
  const triangles = reader.rest();
  return { info, triangles };
}

/** Decisions's payload (without the frame header) */
export function encodeDecisionsResponse(value: DecisionsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.decisions);
  return writer.finish();
}

/** Reads Decisions's payload; bytes after the last field are ignored */
export function decodeDecisionsResponse(payload: Uint8Array): DecisionsResponse {
  const reader = new ProtocolReader(payload);
  const decisions = reader.json() as DecisionInfo[];
  return { decisions };
}

/** Animations's payload (without the frame header) */
export function encodeAnimationsResponse(value: AnimationsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads Animations's payload; bytes after the last field are ignored */
export function decodeAnimationsResponse(payload: Uint8Array): AnimationsResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as AnimationsInfo;
  return { info };
}

/** LuaFields's payload (without the frame header) */
export function encodeLuaFieldsResponse(value: LuaFieldsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.schema);
  return writer.finish();
}

/** Reads LuaFields's payload; bytes after the last field are ignored */
export function decodeLuaFieldsResponse(payload: Uint8Array): LuaFieldsResponse {
  const reader = new ProtocolReader(payload);
  const schema = reader.json() as ComponentSchema;
  return { schema };
}

/** ProjectInfo's payload (without the frame header) */
export function encodeProjectInfoResponse(value: ProjectInfoResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.rootPath);
  writer.string(value.userDataPath);
  writer.json(value.project);
  return writer.finish();
}

/** Reads ProjectInfo's payload; bytes after the last field are ignored */
export function decodeProjectInfoResponse(payload: Uint8Array): ProjectInfoResponse {
  const reader = new ProtocolReader(payload);
  const rootPath = reader.string();
  const userDataPath = reader.string();
  const project = reader.json() as ProjectFile;
  return { rootPath, userDataPath, project };
}

/** EditorExtensions's payload (without the frame header) */
export function encodeEditorExtensionsResponse(value: EditorExtensionsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads EditorExtensions's payload; bytes after the last field are ignored */
export function decodeEditorExtensionsResponse(payload: Uint8Array): EditorExtensionsResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as EditorExtensionsInfo;
  return { info };
}

/** EditorUi's payload (without the frame header) */
export function encodeEditorUiResponse(value: EditorUiResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.ui);
  return writer.finish();
}

/** Reads EditorUi's payload; bytes after the last field are ignored */
export function decodeEditorUiResponse(payload: Uint8Array): EditorUiResponse {
  const reader = new ProtocolReader(payload);
  const ui = reader.json() as EditorUiInfo;
  return { ui };
}

/** ExtensionResult's payload (without the frame header) */
export function encodeExtensionResultResponse(value: ExtensionResultResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.label);
  writer.u32(value.revision);
  writer.bool(value.canUndo);
  writer.bool(value.canRedo);
  writer.u32(value.savedRevision);
  writer.json(value.result);
  return writer.finish();
}

/** Reads ExtensionResult's payload; bytes after the last field are ignored */
export function decodeExtensionResultResponse(payload: Uint8Array): ExtensionResultResponse {
  const reader = new ProtocolReader(payload);
  const label = reader.string();
  const revision = reader.u32();
  const canUndo = reader.bool();
  const canRedo = reader.bool();
  const savedRevision = reader.u32();
  const result = reader.json() as ExtensionResultInfo;
  return { label, revision, canUndo, canRedo, savedRevision, result };
}

/** EditResult's payload (without the frame header) */
export function encodeEditResultResponse(value: EditResultResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.label);
  writer.u32(value.revision);
  writer.bool(value.canUndo);
  writer.bool(value.canRedo);
  writer.u32(value.savedRevision);
  return writer.finish();
}

/** Reads EditResult's payload; bytes after the last field are ignored */
export function decodeEditResultResponse(payload: Uint8Array): EditResultResponse {
  const reader = new ProtocolReader(payload);
  const label = reader.string();
  const revision = reader.u32();
  const canUndo = reader.bool();
  const canRedo = reader.bool();
  const savedRevision = reader.u32();
  return { label, revision, canUndo, canRedo, savedRevision };
}

/** History's payload (without the frame header) */
export function encodeHistoryResponse(value: HistoryResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.u32(value.cursor);
  writer.json(value.entries);
  return writer.finish();
}

/** Reads History's payload; bytes after the last field are ignored */
export function decodeHistoryResponse(payload: Uint8Array): HistoryResponse {
  const reader = new ProtocolReader(payload);
  const cursor = reader.u32();
  const entries = reader.json() as HistoryEntry[];
  return { cursor, entries };
}

/** Autosave's payload (without the frame header) */
export function encodeAutosaveResponse(value: AutosaveResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads Autosave's payload; bytes after the last field are ignored */
export function decodeAutosaveResponse(payload: Uint8Array): AutosaveResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as AutosaveInfo;
  return { info };
}

/** PlaySnapshot's payload (without the frame header) */
export function encodePlaySnapshotResponse(value: PlaySnapshotResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.file);
  return writer.finish();
}

/** Reads PlaySnapshot's payload; bytes after the last field are ignored */
export function decodePlaySnapshotResponse(payload: Uint8Array): PlaySnapshotResponse {
  const reader = new ProtocolReader(payload);
  const file = reader.string();
  return { file };
}

/** PlayState's payload (without the frame header) */
export function encodePlayStateResponse(value: PlayStateResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.state);
  writer.u32(value.frame);
  writer.f32(value.time);
  return writer.finish();
}

/** Reads PlayState's payload; bytes after the last field are ignored */
export function decodePlayStateResponse(payload: Uint8Array): PlayStateResponse {
  const reader = new ProtocolReader(payload);
  const state = reader.string();
  const frame = reader.u32();
  const time = reader.f32();
  return { state, frame, time };
}

/** LuaSyntax's payload (without the frame header) */
export function encodeLuaSyntaxResponse(value: LuaSyntaxResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.result);
  return writer.finish();
}

/** Reads LuaSyntax's payload; bytes after the last field are ignored */
export function decodeLuaSyntaxResponse(payload: Uint8Array): LuaSyntaxResponse {
  const reader = new ProtocolReader(payload);
  const result = reader.json() as LuaSyntaxResult;
  return { result };
}

/** AssetPreview's payload (without the frame header) */
export function encodeAssetPreviewResponse(value: AssetPreviewResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  writer.bytes(value.pixels);
  return writer.finish();
}

/** Reads AssetPreview's payload; bytes after the last field are ignored */
export function decodeAssetPreviewResponse(payload: Uint8Array): AssetPreviewResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as AssetPreviewInfo;
  const pixels = reader.rest();
  return { info, pixels };
}

/** PhysicsBackends's payload (without the frame header) */
export function encodePhysicsBackendsResponse(value: PhysicsBackendsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads PhysicsBackends's payload; bytes after the last field are ignored */
export function decodePhysicsBackendsResponse(payload: Uint8Array): PhysicsBackendsResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PhysicsBackendsInfo;
  return { info };
}

/** NetworkSettings's payload (without the frame header) */
export function encodeNetworkSettingsResponse(value: NetworkSettingsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads NetworkSettings's payload; bytes after the last field are ignored */
export function decodeNetworkSettingsResponse(payload: Uint8Array): NetworkSettingsResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as NetworkSettingsInfo;
  return { info };
}

/** NetworkValidation's payload (without the frame header) */
export function encodeNetworkValidationResponse(value: NetworkValidationResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.report);
  return writer.finish();
}

/** Reads NetworkValidation's payload; bytes after the last field are ignored */
export function decodeNetworkValidationResponse(payload: Uint8Array): NetworkValidationResponse {
  const reader = new ProtocolReader(payload);
  const report = reader.json() as NetworkValidationReport;
  return { report };
}

/** AssetsMoved's payload (without the frame header) */
export function encodeAssetsMovedResponse(value: AssetsMovedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.result);
  return writer.finish();
}

/** Reads AssetsMoved's payload; bytes after the last field are ignored */
export function decodeAssetsMovedResponse(payload: Uint8Array): AssetsMovedResponse {
  const reader = new ProtocolReader(payload);
  const result = reader.json() as AssetsMovedResult;
  return { result };
}

/** PrefabStageInfo's payload (without the frame header) */
export function encodePrefabStageInfoResponse(value: PrefabStageInfoResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads PrefabStageInfo's payload; bytes after the last field are ignored */
export function decodePrefabStageInfoResponse(payload: Uint8Array): PrefabStageInfoResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PrefabStageInfo;
  return { info };
}

/** PrefabOverrides's payload (without the frame header) */
export function encodePrefabOverridesResponse(value: PrefabOverridesResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads PrefabOverrides's payload; bytes after the last field are ignored */
export function decodePrefabOverridesResponse(payload: Uint8Array): PrefabOverridesResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PrefabOverridesInfo;
  return { info };
}

/** EngineStats's payload (without the frame header) */
export function encodeEngineStatsResponse(value: EngineStatsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.stats);
  return writer.finish();
}

/** Reads EngineStats's payload; bytes after the last field are ignored */
export function decodeEngineStatsResponse(payload: Uint8Array): EngineStatsResponse {
  const reader = new ProtocolReader(payload);
  const stats = reader.json() as EngineStats;
  return { stats };
}

/** Profile's payload (without the frame header) */
export function encodeProfileResponse(value: ProfileResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  writer.bytes(value.data);
  return writer.finish();
}

/** Reads Profile's payload; bytes after the last field are ignored */
export function decodeProfileResponse(payload: Uint8Array): ProfileResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as ProfileInfo;
  const data = reader.rest();
  return { info, data };
}

/** ShaderInfo's payload (without the frame header) */
export function encodeShaderInfoResponse(value: ShaderInfoResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads ShaderInfo's payload; bytes after the last field are ignored */
export function decodeShaderInfoResponse(payload: Uint8Array): ShaderInfoResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as ShaderInfo;
  return { info };
}

/** Plugins's payload (without the frame header) */
export function encodePluginsResponse(value: PluginsResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads Plugins's payload; bytes after the last field are ignored */
export function decodePluginsResponse(payload: Uint8Array): PluginsResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PluginsInfo;
  return { info };
}

/** Build's payload (without the frame header) */
export function encodeBuildResponse(value: BuildResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads Build's payload; bytes after the last field are ignored */
export function decodeBuildResponse(payload: Uint8Array): BuildResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as BuildInfo;
  return { info };
}

/** BuildArtifact's payload (without the frame header) */
export function encodeBuildArtifactResponse(value: BuildArtifactResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  writer.bytes(value.data);
  return writer.finish();
}

/** Reads BuildArtifact's payload; bytes after the last field are ignored */
export function decodeBuildArtifactResponse(payload: Uint8Array): BuildArtifactResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as BuildArtifactInfo;
  const data = reader.rest();
  return { info, data };
}

/** Port's payload (without the frame header) */
export function encodePortResponse(value: PortResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  writer.bytes(value.data);
  return writer.finish();
}

/** Reads Port's payload; bytes after the last field are ignored */
export function decodePortResponse(payload: Uint8Array): PortResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PortInfo;
  const data = reader.rest();
  return { info, data };
}

/** PluginStore's payload (without the frame header) */
export function encodePluginStoreResponse(value: PluginStoreResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads PluginStore's payload; bytes after the last field are ignored */
export function decodePluginStoreResponse(payload: Uint8Array): PluginStoreResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as PluginStoreInfo;
  return { info };
}

/** RemotePlay's payload (without the frame header) */
export function encodeRemotePlayResponse(value: RemotePlayResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.json(value.info);
  return writer.finish();
}

/** Reads RemotePlay's payload; bytes after the last field are ignored */
export function decodeRemotePlayResponse(payload: Uint8Array): RemotePlayResponse {
  const reader = new ProtocolReader(payload);
  const info = reader.json() as RemotePlayInfo;
  return { info };
}

/** ErrorCoded's payload (without the frame header) */
export function encodeErrorCodedResponse(value: ErrorCodedResponse): Uint8Array {
  const writer = new ProtocolWriter();
  writer.string(value.message);
  writer.string(value.code);
  return writer.finish();
}

/** Reads ErrorCoded's payload; bytes after the last field are ignored */
export function decodeErrorCodedResponse(payload: Uint8Array): ErrorCodedResponse {
  const reader = new ProtocolReader(payload);
  const message = reader.string();
  const code = reader.string();
  return { message, code };
}

/** Each command's request codecs, for commands with request fields */
export const RequestCodecs = {
  SetViewportSize: { encode: encodeSetViewportSizeRequest, decode: decodeSetViewportSizeRequest },
  Hello: { encode: encodeHelloRequest, decode: decodeHelloRequest },
  PollEvents: { encode: encodePollEventsRequest, decode: decodePollEventsRequest },
  RenderFrameIfChanged: { encode: encodeRenderFrameIfChangedRequest, decode: decodeRenderFrameIfChangedRequest },
  SetCameraPosition: { encode: encodeSetCameraPositionRequest, decode: decodeSetCameraPositionRequest },
  SetEditorCamera: { encode: encodeSetEditorCameraRequest, decode: decodeSetEditorCameraRequest },
  PickEntity: { encode: encodePickEntityRequest, decode: decodePickEntityRequest },
  PickEntities: { encode: encodePickEntitiesRequest, decode: decodePickEntitiesRequest },
  GetEntityBounds: { encode: encodeGetEntityBoundsRequest, decode: decodeGetEntityBoundsRequest },
  CreateScene: { encode: encodeCreateSceneRequest, decode: decodeCreateSceneRequest },
  LoadScene: { encode: encodeLoadSceneRequest, decode: decodeLoadSceneRequest },
  DeleteScene: { encode: encodeDeleteSceneRequest, decode: decodeDeleteSceneRequest },
  OpenScene: { encode: encodeOpenSceneRequest, decode: decodeOpenSceneRequest },
  SaveSceneToFile: { encode: encodeSaveSceneToFileRequest, decode: decodeSaveSceneToFileRequest },
  NewScene: { encode: encodeNewSceneRequest, decode: decodeNewSceneRequest },
  CreateEntity: { encode: encodeCreateEntityRequest, decode: decodeCreateEntityRequest },
  DestroyEntity: { encode: encodeDestroyEntityRequest, decode: decodeDestroyEntityRequest },
  SetEntityTransform: { encode: encodeSetEntityTransformRequest, decode: decodeSetEntityTransformRequest },
  GetEntityTransform: { encode: encodeGetEntityTransformRequest, decode: decodeGetEntityTransformRequest },
  CreateEntityEx: { encode: encodeCreateEntityExRequest, decode: decodeCreateEntityExRequest },
  SetEntityParent: { encode: encodeSetEntityParentRequest, decode: decodeSetEntityParentRequest },
  SetEntityProperties: { encode: encodeSetEntityPropertiesRequest, decode: decodeSetEntityPropertiesRequest },
  DuplicateEntity: { encode: encodeDuplicateEntityRequest, decode: decodeDuplicateEntityRequest },
  SerializeEntities: { encode: encodeSerializeEntitiesRequest, decode: decodeSerializeEntitiesRequest },
  InstantiateEntities: { encode: encodeInstantiateEntitiesRequest, decode: decodeInstantiateEntitiesRequest },
  GetEntity: { encode: encodeGetEntityRequest, decode: decodeGetEntityRequest },
  SetLocalTransform: { encode: encodeSetLocalTransformRequest, decode: decodeSetLocalTransformRequest },
  CreateScript: { encode: encodeCreateScriptRequest, decode: decodeCreateScriptRequest },
  RevertPrefabOverrides: { encode: encodeRevertPrefabOverridesRequest, decode: decodeRevertPrefabOverridesRequest },
  ApplyPrefabOverrides: { encode: encodeApplyPrefabOverridesRequest, decode: decodeApplyPrefabOverridesRequest },
  ListAssets: { encode: encodeListAssetsRequest, decode: decodeListAssetsRequest },
  GetAssetInfo: { encode: encodeGetAssetInfoRequest, decode: decodeGetAssetInfoRequest },
  SetImportSettings: { encode: encodeSetImportSettingsRequest, decode: decodeSetImportSettingsRequest },
  ReadTextAsset: { encode: encodeReadTextAssetRequest, decode: decodeReadTextAssetRequest },
  WriteTextAsset: { encode: encodeWriteTextAssetRequest, decode: decodeWriteTextAssetRequest },
  CreateScriptAsset: { encode: encodeCreateScriptAssetRequest, decode: decodeCreateScriptAssetRequest },
  CreateFolder: { encode: encodeCreateFolderRequest, decode: decodeCreateFolderRequest },
  AddComponent: { encode: encodeAddComponentRequest, decode: decodeAddComponentRequest },
  RemoveComponent: { encode: encodeRemoveComponentRequest, decode: decodeRemoveComponentRequest },
  SetComponentFields: { encode: encodeSetComponentFieldsRequest, decode: decodeSetComponentFieldsRequest },
  GetComponent: { encode: encodeGetComponentRequest, decode: decodeGetComponentRequest },
  ListStoreEntities: { encode: encodeListStoreEntitiesRequest, decode: decodeListStoreEntitiesRequest },
  GetStoreEntities: { encode: encodeGetStoreEntitiesRequest, decode: decodeGetStoreEntitiesRequest },
  SetStoreEntityComponent: { encode: encodeSetStoreEntityComponentRequest, decode: decodeSetStoreEntityComponentRequest },
  BakeNavMesh: { encode: encodeBakeNavMeshRequest, decode: decodeBakeNavMeshRequest },
  GetNavMesh: { encode: encodeGetNavMeshRequest, decode: decodeGetNavMeshRequest },
  GetDecisions: { encode: encodeGetDecisionsRequest, decode: decodeGetDecisionsRequest },
  GetAnimations: { encode: encodeGetAnimationsRequest, decode: decodeGetAnimationsRequest },
  PreviewAnimation: { encode: encodePreviewAnimationRequest, decode: decodePreviewAnimationRequest },
  GetLuaFields: { encode: encodeGetLuaFieldsRequest, decode: decodeGetLuaFieldsRequest },
  SetProjectSettings: { encode: encodeSetProjectSettingsRequest, decode: decodeSetProjectSettingsRequest },
  SetStartupScene: { encode: encodeSetStartupSceneRequest, decode: decodeSetStartupSceneRequest },
  SetBuildTargets: { encode: encodeSetBuildTargetsRequest, decode: decodeSetBuildTargetsRequest },
  SetBuildSettings: { encode: encodeSetBuildSettingsRequest, decode: decodeSetBuildSettingsRequest },
  InvokeMenuItem: { encode: encodeInvokeMenuItemRequest, decode: decodeInvokeMenuItemRequest },
  InvokeInspectorAction: { encode: encodeInvokeInspectorActionRequest, decode: decodeInvokeInspectorActionRequest },
  BeginEditGroup: { encode: encodeBeginEditGroupRequest, decode: decodeBeginEditGroupRequest },
  WritePlaySnapshot: { encode: encodeWritePlaySnapshotRequest, decode: decodeWritePlaySnapshotRequest },
  SetPaused: { encode: encodeSetPausedRequest, decode: decodeSetPausedRequest },
  Step: { encode: encodeStepRequest, decode: decodeStepRequest },
  SendInput: { encode: encodeSendInputRequest, decode: decodeSendInputRequest },
  SetEditorViewOptions: { encode: encodeSetEditorViewOptionsRequest, decode: decodeSetEditorViewOptionsRequest },
  CheckLuaSyntax: { encode: encodeCheckLuaSyntaxRequest, decode: decodeCheckLuaSyntaxRequest },
  GetAssetPreview: { encode: encodeGetAssetPreviewRequest, decode: decodeGetAssetPreviewRequest },
  CreatePrefab: { encode: encodeCreatePrefabRequest, decode: decodeCreatePrefabRequest },
  InstantiatePrefab: { encode: encodeInstantiatePrefabRequest, decode: decodeInstantiatePrefabRequest },
  ApplyPrefab: { encode: encodeApplyPrefabRequest, decode: decodeApplyPrefabRequest },
  UnpackPrefab: { encode: encodeUnpackPrefabRequest, decode: decodeUnpackPrefabRequest },
  SetPhysicsBackend: { encode: encodeSetPhysicsBackendRequest, decode: decodeSetPhysicsBackendRequest },
  SetNetworkSettings: { encode: encodeSetNetworkSettingsRequest, decode: decodeSetNetworkSettingsRequest },
  GetNetworkValidation: { encode: encodeGetNetworkValidationRequest, decode: decodeGetNetworkValidationRequest },
  MoveAsset: { encode: encodeMoveAssetRequest, decode: decodeMoveAssetRequest },
  OpenPrefabStage: { encode: encodeOpenPrefabStageRequest, decode: decodeOpenPrefabStageRequest },
  SetPrefabStageMode: { encode: encodeSetPrefabStageModeRequest, decode: decodeSetPrefabStageModeRequest },
  ClosePrefabStage: { encode: encodeClosePrefabStageRequest, decode: decodeClosePrefabStageRequest },
  GetPrefabOverrides: { encode: encodeGetPrefabOverridesRequest, decode: decodeGetPrefabOverridesRequest },
  GetEngineStats: { encode: encodeGetEngineStatsRequest, decode: decodeGetEngineStatsRequest },
  StartProfile: { encode: encodeStartProfileRequest, decode: decodeStartProfileRequest },
  GetProfile: { encode: encodeGetProfileRequest, decode: decodeGetProfileRequest },
  GetShaderInfo: { encode: encodeGetShaderInfoRequest, decode: decodeGetShaderInfoRequest },
  BuildDoctor: { encode: encodeBuildDoctorRequest, decode: decodeBuildDoctorRequest },
  BuildStart: { encode: encodeBuildStartRequest, decode: decodeBuildStartRequest },
  BuildArtifact: { encode: encodeBuildArtifactRequest, decode: decodeBuildArtifactRequest },
  BuildDelete: { encode: encodeBuildDeleteRequest, decode: decodeBuildDeleteRequest },
  PortOpen: { encode: encodePortOpenRequest, decode: decodePortOpenRequest },
  PortData: { encode: encodePortDataRequest, decode: decodePortDataRequest },
  PortClose: { encode: encodePortCloseRequest, decode: decodePortCloseRequest },
  PluginStoreStart: { encode: encodePluginStoreStartRequest, decode: decodePluginStoreStartRequest },
  RemotePlayStart: { encode: encodeRemotePlayStartRequest, decode: decodeRemotePlayStartRequest },
  GetBuildState: { encode: encodeGetBuildStateRequest, decode: decodeGetBuildStateRequest },
} as const;

/** Each response's codecs */
export const ResponseCodecs = {
  Ok: { encode: encodeOkResponse, decode: decodeOkResponse },
  Error: { encode: encodeErrorResponse, decode: decodeErrorResponse },
  FrameData: { encode: encodeFrameDataResponse, decode: decodeFrameDataResponse },
  AudioSamples: { encode: encodeAudioSamplesResponse, decode: decodeAudioSamplesResponse },
  ServerInfo: { encode: encodeServerInfoResponse, decode: decodeServerInfoResponse },
  Events: { encode: encodeEventsResponse, decode: decodeEventsResponse },
  FrameUpdate: { encode: encodeFrameUpdateResponse, decode: decodeFrameUpdateResponse },
  CameraPosition: { encode: encodeCameraPositionResponse, decode: decodeCameraPositionResponse },
  EditorCamera: { encode: encodeEditorCameraResponse, decode: decodeEditorCameraResponse },
  PickResult: { encode: encodePickResultResponse, decode: decodePickResultResponse },
  PickResults: { encode: encodePickResultsResponse, decode: decodePickResultsResponse },
  Bounds: { encode: encodeBoundsResponse, decode: decodeBoundsResponse },
  SceneData: { encode: encodeSceneDataResponse, decode: decodeSceneDataResponse },
  SceneInfo: { encode: encodeSceneInfoResponse, decode: decodeSceneInfoResponse },
  Hierarchy: { encode: encodeHierarchyResponse, decode: decodeHierarchyResponse },
  EntityCreated: { encode: encodeEntityCreatedResponse, decode: decodeEntityCreatedResponse },
  EntityTransform: { encode: encodeEntityTransformResponse, decode: decodeEntityTransformResponse },
  EntityList: { encode: encodeEntityListResponse, decode: decodeEntityListResponse },
  SerializedEntities: { encode: encodeSerializedEntitiesResponse, decode: decodeSerializedEntitiesResponse },
  EntitiesCreated: { encode: encodeEntitiesCreatedResponse, decode: decodeEntitiesCreatedResponse },
  EntityData: { encode: encodeEntityDataResponse, decode: decodeEntityDataResponse },
  ScriptData: { encode: encodeScriptDataResponse, decode: decodeScriptDataResponse },
  AssetList: { encode: encodeAssetListResponse, decode: decodeAssetListResponse },
  AssetDetail: { encode: encodeAssetDetailResponse, decode: decodeAssetDetailResponse },
  TextData: { encode: encodeTextDataResponse, decode: decodeTextDataResponse },
  AssetCreated: { encode: encodeAssetCreatedResponse, decode: decodeAssetCreatedResponse },
  EngineHealth: { encode: encodeEngineHealthResponse, decode: decodeEngineHealthResponse },
  ComponentTypes: { encode: encodeComponentTypesResponse, decode: decodeComponentTypesResponse },
  ComponentAdded: { encode: encodeComponentAddedResponse, decode: decodeComponentAddedResponse },
  ComponentData: { encode: encodeComponentDataResponse, decode: decodeComponentDataResponse },
  EntityComponentTypes: { encode: encodeEntityComponentTypesResponse, decode: decodeEntityComponentTypesResponse },
  StoreEntityList: { encode: encodeStoreEntityListResponse, decode: decodeStoreEntityListResponse },
  StoreEntities: { encode: encodeStoreEntitiesResponse, decode: decodeStoreEntitiesResponse },
  NavMesh: { encode: encodeNavMeshResponse, decode: decodeNavMeshResponse },
  Decisions: { encode: encodeDecisionsResponse, decode: decodeDecisionsResponse },
  Animations: { encode: encodeAnimationsResponse, decode: decodeAnimationsResponse },
  LuaFields: { encode: encodeLuaFieldsResponse, decode: decodeLuaFieldsResponse },
  ProjectInfo: { encode: encodeProjectInfoResponse, decode: decodeProjectInfoResponse },
  EditorExtensions: { encode: encodeEditorExtensionsResponse, decode: decodeEditorExtensionsResponse },
  EditorUi: { encode: encodeEditorUiResponse, decode: decodeEditorUiResponse },
  ExtensionResult: { encode: encodeExtensionResultResponse, decode: decodeExtensionResultResponse },
  EditResult: { encode: encodeEditResultResponse, decode: decodeEditResultResponse },
  History: { encode: encodeHistoryResponse, decode: decodeHistoryResponse },
  Autosave: { encode: encodeAutosaveResponse, decode: decodeAutosaveResponse },
  PlaySnapshot: { encode: encodePlaySnapshotResponse, decode: decodePlaySnapshotResponse },
  PlayState: { encode: encodePlayStateResponse, decode: decodePlayStateResponse },
  LuaSyntax: { encode: encodeLuaSyntaxResponse, decode: decodeLuaSyntaxResponse },
  AssetPreview: { encode: encodeAssetPreviewResponse, decode: decodeAssetPreviewResponse },
  PhysicsBackends: { encode: encodePhysicsBackendsResponse, decode: decodePhysicsBackendsResponse },
  NetworkSettings: { encode: encodeNetworkSettingsResponse, decode: decodeNetworkSettingsResponse },
  NetworkValidation: { encode: encodeNetworkValidationResponse, decode: decodeNetworkValidationResponse },
  AssetsMoved: { encode: encodeAssetsMovedResponse, decode: decodeAssetsMovedResponse },
  PrefabStageInfo: { encode: encodePrefabStageInfoResponse, decode: decodePrefabStageInfoResponse },
  PrefabOverrides: { encode: encodePrefabOverridesResponse, decode: decodePrefabOverridesResponse },
  EngineStats: { encode: encodeEngineStatsResponse, decode: decodeEngineStatsResponse },
  Profile: { encode: encodeProfileResponse, decode: decodeProfileResponse },
  ShaderInfo: { encode: encodeShaderInfoResponse, decode: decodeShaderInfoResponse },
  Plugins: { encode: encodePluginsResponse, decode: decodePluginsResponse },
  Build: { encode: encodeBuildResponse, decode: decodeBuildResponse },
  BuildArtifact: { encode: encodeBuildArtifactResponse, decode: decodeBuildArtifactResponse },
  Port: { encode: encodePortResponse, decode: decodePortResponse },
  PluginStore: { encode: encodePluginStoreResponse, decode: decodePluginStoreResponse },
  RemotePlay: { encode: encodeRemotePlayResponse, decode: decodeRemotePlayResponse },
  ErrorCoded: { encode: encodeErrorCodedResponse, decode: decodeErrorCodedResponse },
} as const;
