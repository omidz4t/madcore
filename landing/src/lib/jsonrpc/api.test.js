import assert from 'node:assert/strict';
import test from 'node:test';
import { readFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { linkPayload, parseApiRsSource, parseTypesRsSource } from '../../../scripts/generate-jsonrpc-api.mjs';
import { prepareMethodDocMarkdown } from './docMarkdown.js';
import { buildRpcRequest, buildShellSample, defaultFor } from './samples.js';

const __dirname = dirname(fileURLToPath(import.meta.url));
const GENERATED_PATH = join(__dirname, '../assets/jsonrpc-api.json');

test('generated jsonrpc-api.json includes Madcore methods and Web socket variant', async () => {
	const raw = await readFile(GENERATED_PATH, 'utf8');
	const api = JSON.parse(raw);

	assert.ok(api.functions.length > 100, 'expected > 100 JSON-RPC methods');
	assert.ok(api.types.length > 20, 'expected > 20 JSON-RPC types');
	assert.ok(api.sections.length > 5, 'expected > 5 API sections');

	const addTransport = api.functions.find((fn) => fn.name === 'add_or_update_transport');
	assert.ok(addTransport, 'expected add_or_update_transport method');
	assert.ok(
		addTransport.inputs.some((input) => input.type === 'EnteredLoginParam'),
		'expected EnteredLoginParam input'
	);
	assert.ok(
		addTransport.dcps?.some((dcp) => dcp.id === 'DCP-0010') &&
			addTransport.dcps?.some((dcp) => dcp.id === 'DCP-X001'),
		'expected add_or_update_transport to link to DCP-0010 and DCP-X001'
	);

	const socketType = api.types.find((t) => t.name === 'Socket');
	assert.ok(socketType, 'expected Socket enum');
	assert.ok(
		socketType.fields.some((f) => f.name === 'Web'),
		'expected Socket::Web variant from Madcore'
	);
	assert.ok(
		socketType.dcps?.some((dcp) => dcp.id === 'DCP-X001'),
		'expected Socket to link to DCP-X001'
	);
});

test('parseApiRsSource and linkPayload extract sections and link type spans', () => {
	const apiSource = `
#[rpc(all_positional, ts_outdir = "typescript/generated")]
impl CommandApi {
    // ---------------------------------------------
    // Transport
    // ---------------------------------------------

    /// Configure a relay transport.
    async fn add_transport(&self, account_id: u32, param: EnteredLoginParam) -> Result<()> {
        Ok(())
    }
}
`;
	const typeSource = `
/// Login parameters.
pub struct EnteredLoginParam {
    pub addr: String,
    pub socket: Socket,
}

pub enum Socket {
    Automatic,
    Web,
}
`;
	const { sections, functions } = parseApiRsSource(apiSource);
	const types = parseTypesRsSource(typeSource, 'login_param');
	const payload = linkPayload({ sections, functions, types });

	assert.equal(payload.sections[0].title, 'Transport');
	assert.equal(payload.functions[0].name, 'add_transport');
	assert.deepEqual(payload.functions[0].inputs[1].spans, [
		{ text: 'EnteredLoginParam', type: 'EnteredLoginParam' }
	]);
	assert.deepEqual(payload.types[0].fields[1].spans, [{ text: 'Socket', type: 'Socket' }]);
});

test('prepareMethodDocMarkdown links methods and types', () => {
	const md = 'See [`CommandApi::add_account`] and [`EnteredLoginParam`].';
	const html = prepareMethodDocMarkdown(
		md,
		new Set(['add_account']),
		new Set(['EnteredLoginParam']),
		'/madcore'
	);
	assert.match(html, /href="\/madcore\/jsonrpc\/method\/add_account"/);
	assert.match(html, /href="\/madcore\/jsonrpc\/type\/EnteredLoginParam"/);
});

test('samples build valid JSON-RPC 2.0 shell command', () => {
	const req = buildRpcRequest('get_system_info', []);
	assert.deepEqual(req, { jsonrpc: '2.0', id: 1, method: 'get_system_info', params: [] });
	const cmd = buildShellSample(req, { accountsPath: './accounts', binaryPath: 'deltachat-rpc-server' });
	assert.match(cmd, /"method":"get_system_info"/);
	assert.match(cmd, /deltachat-rpc-server/);
	assert.equal(defaultFor('Option<String>', new Map()), null);
});
