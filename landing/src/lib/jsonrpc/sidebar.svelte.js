export const SIDEBAR_WIDTH_MIN = 220;
export const SIDEBAR_WIDTH_MAX = 420;
export const SIDE_SPLIT_MIN = 35;
export const SIDE_SPLIT_MAX = 72;

export const jsonRpcUi = $state({
	sidebarOpen: false,
	sidebarWidth: 264,
	sideSplit: 56,
	playgroundOnly: false
});

export function openJsonRpcSidebar() {
	jsonRpcUi.sidebarOpen = true;
}

export function closeJsonRpcSidebar() {
	jsonRpcUi.sidebarOpen = false;
}

export function toggleJsonRpcSidebar() {
	jsonRpcUi.sidebarOpen = !jsonRpcUi.sidebarOpen;
}

/** @param {number} width */
export function setJsonRpcSidebarWidth(width) {
	jsonRpcUi.sidebarWidth = Math.max(SIDEBAR_WIDTH_MIN, Math.min(SIDEBAR_WIDTH_MAX, Math.round(width)));
}

/** @param {number} ratio */
export function setJsonRpcSideSplit(ratio) {
	jsonRpcUi.sideSplit = Math.max(SIDE_SPLIT_MIN, Math.min(SIDE_SPLIT_MAX, Math.round(ratio)));
}

export function toggleJsonRpcPlaygroundOnly() {
	jsonRpcUi.playgroundOnly = !jsonRpcUi.playgroundOnly;
}
