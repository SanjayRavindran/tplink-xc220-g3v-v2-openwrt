'use strict';
'require view';
'require rpc';
'require poll';
'require ui';

var callHw = rpc.declare({ object: 'xc220', method: 'hw', expect: {} });
var callOptics = rpc.declare({ object: 'xc220', method: 'optics', expect: {} });
var callSwitch = rpc.declare({ object: 'xc220', method: 'switch', expect: {} });
var callOffload = rpc.declare({ object: 'xc220', method: 'offload', expect: {} });
var callFxs = rpc.declare({ object: 'xc220', method: 'fxs', expect: {} });
var callBob = rpc.declare({ object: 'xc220', method: 'bob', expect: {} });
var callBobDiag = rpc.declare({ object: 'xc220', method: 'bob_diag', expect: {} });
var callBobTxCal = rpc.declare({ object: 'xc220', method: 'bob_tx_cal', expect: {} });
var callBobTxRearm = rpc.declare({ object: 'xc220', method: 'bob_tx_rearm', expect: {} });
var callBobSet = rpc.declare({ object: 'xc220', method: 'bob_set', params: ['kv', 'save_override'], expect: {} });
var callFxsRing = rpc.declare({ object: 'xc220', method: 'fxs_ring', params: ['enable'], expect: {} });

return view.extend({
	load: function() {
		return Promise.all([callHw(), callOptics(), callSwitch(), callOffload(), callFxs(), callBob(), callBobDiag()]);
	},

	render: function(data) {
		var hw = data[0] || {}, optics = data[1] || {}, sw = data[2] || {},
		    off = data[3] || {}, fxs = data[4] || {}, bob = data[5] || {}, bdiag = data[6] || {};

		var misc = hw.misc || {}, crypto = hw.crypto || {};
		var hm = (optics.hwmon && optics.hwmon[0]) || {};
		var feKey = Object.keys(optics.optical_frontend || {})[0];
		var fe = feKey ? optics.optical_frontend[feKey] : {};

		var rows = function(pairs) {
			return E('table', { 'class': 'table' }, pairs.map(function(p) {
				return E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left', 'width': '35%' }, p[0]),
					E('td', { 'class': 'td left' }, String(p[1] != null ? p[1] : '-'))
				]);
			}));
		};

		var portRows = [
			E('tr', { 'class': 'tr table-titles' }, [
				E('th', { 'class': 'th' }, _('Port')),
				E('th', { 'class': 'th' }, _('Link')),
				E('th', { 'class': 'th' }, _('Speed')),
				E('th', { 'class': 'th' }, _('RX / TX Bytes')),
				E('th', { 'class': 'th' }, _('Loop Events'))
			])
		];
		var lports = (sw.loopd && sw.loopd.ports) || [];
		(sw.ports || []).forEach(function(p) {
			var lp = lports.filter(function(x) { return x.ifname === p.ifname; })[0] || {};
			portRows.push(E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td' }, p.ifname),
				E('td', { 'class': 'td' }, p.carrier ? _('UP') : _('DOWN')),
				E('td', { 'class': 'td' }, p.carrier ? (p.speed + 'M ' + (p.duplex || '')) : '-'),
				E('td', { 'class': 'td' }, p.rx_bytes + ' / ' + p.tx_bytes),
				E('td', { 'class': 'td' }, (lp.rx_loops || 0) + (lp.blocked ? ' (BLOCKED)' : ''))
			]));
		});

		var ringBtn = E('button', {
			'class': 'cbi-button cbi-button-action',
			'click': ui.createHandlerFn(this, function() {
				return callFxsRing(1).then(function() {
					ui.addNotification(null, E('p', _('Triggered FXS1 ring cadence.')), 'info');
				});
			})
		}, _('Ring Test FXS1'));

		var stopRingBtn = E('button', {
			'class': 'cbi-button cbi-button-reset',
			'click': ui.createHandlerFn(this, function() {
				return callFxsRing(0);
			})
		}, _('Stop Ring'));

		var txCalBtn = E('button', {
			'class': 'cbi-button cbi-button-action',
			'click': ui.createHandlerFn(this, function() {
				return callBobTxCal().then(function(r) {
					ui.addNotification(null, E('p', r && r.ok ? _('TX timing calibration triggered.') : _('TX timing calibration failed.')), r && r.ok ? 'info' : 'warning');
				});
			})
		}, _('TX Timing Cal'));

		var txRearmBtn = E('button', {
			'class': 'cbi-button cbi-button-action',
			'click': ui.createHandlerFn(this, function() {
				return callBobTxRearm().then(function(r) {
					ui.addNotification(null, E('p', r && r.ok ? _('TX rearm triggered.') : _('TX rearm failed.')), r && r.ok ? 'info' : 'warning');
				});
			})
		}, _('TX Rearm'));

		var kvInput = E('input', { 'type': 'text', 'class': 'cbi-input-text', 'placeholder': 'iav=1475' });
		var saveCb = E('input', { 'type': 'checkbox' });
		var bobSetBtn = E('button', {
			'class': 'cbi-button cbi-button-apply',
			'click': ui.createHandlerFn(this, function() {
				var kv = (kvInput.value || '').trim();
				if (!kv) return;
				return callBobSet(kv, saveCb.checked ? 1 : 0).then(function(r) {
					ui.addNotification(null, E('p', r && r.ok ? _('Applied BoB RAM calibration: ') + kv : _('Failed: ') + ((r && r.error) || 'error')), r && r.ok ? 'info' : 'warning');
				});
			})
		}, _('Apply BoB RAM'));

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', _('XC220-G3v v2 Hardware Telemetry')),
			E('h3', _('SoC, Factory Misc & EIP-93 Crypto')),
			rows([
				[_('Model / Kernel'), (hw.model || '-') + ' / ' + (hw.kernel || '-')],
				[_('CPU Freq / Governor / Boost'), ((hw.cpu && hw.cpu.cur_khz ? hw.cpu.cur_khz / 1000 : '-') + ' / ' + (hw.cpu && hw.cpu.max_khz ? hw.cpu.max_khz / 1000 : '-') + ' MHz (' + (hw.cpu && hw.cpu.governor || '-') + ', boost=' + (hw.cpu && hw.cpu.boost ? 'ON' : 'OFF') + ')')],
				[_('DDR DRAM (airoha-dramc)'), hw.dram && hw.dram.dram_type ? (hw.dram.dram_type + ' ' + (hw.dram.dram_data_rate || '-') + ' MT/s' + (hw.dram.frequency ? ' (' + Math.round(Number(hw.dram.frequency) / 1000000) + ' MHz)' : '') + ', ' + (hw.dram.dram_size ? Math.round(Number(hw.dram.dram_size) / 1048576) + ' MiB' : '-') + ', ch=' + (hw.dram.channel_count || '-')) : '-'],
				[_('GDMA / Watchdog'), (hw.gdma_channels || 0) + ' channels / ' + ((hw.watchdog && hw.watchdog.status) || '-') + ' (' + ((hw.watchdog && hw.watchdog.timeout) || '-') + 's)'],
				[_('Factory MAC / SN / Zone'), (misc.mac || '-') + ' / ' + (misc.sn || '-') + ' / ' + (misc.zone || '-')],
				[_('Calibration Check'), 'BoB=' + misc.en7571_bob_valid + ', MT7592=' + misc.mt7592_eeprom_valid + ', MT7663=' + misc.mt7663_eeprom_valid],
				[_('EIP-93 HW Crypto'), (crypto.driver || '-') + ' | CBC=' + (crypto.skcipher_mbps || 0) + ' MB/s (' + crypto.skcipher_verified + ') | SHA256=' + (crypto.sha256_mbps || 0) + ' MB/s (' + crypto.sha256_verified + ') | AEAD=' + (crypto.aead_mbps || 0) + ' MB/s (' + crypto.aead_verified + ')']
			]),
			E('h3', _('EN7571 Optical Frontend & DDM')),
			rows([
				[_('Optical Frontend / Protocol'), (fe.vendor || '-') + ' ' + (fe.model || '-') + ' (' + (fe.protocol || '-') + ')'],
				[_('BoB Calibration'), 'valid=' + fe.bob_valid + ' source=' + fe.bob_source + ' chip=' + fe.bob_chip_id],
				[_('Temperature / Voltage / Bias'), (hm.temp_mc != null ? (hm.temp_mc / 1000).toFixed(1) + ' C' : '-') + ' / ' + (hm.vcc_mv != null ? (hm.vcc_mv / 1000).toFixed(2) + ' V' : '-') + ' / ' + (hm.bias_ma != null ? hm.bias_ma + ' mA' : '-')],
				[_('TX / RX Optical Power'), (hm.tx_power_dbm != null ? hm.tx_power_dbm + ' dBm' : '-') + ' / ' + (hm.rx_power_dbm != null ? hm.rx_power_dbm + ' dBm' : '-')]
			]),
			E('h3', _('EN7571 BoB Calibration & Diagnostics')),
			rows([
				[_('BoB Table / Profile / Magic'), (bob.profile || '-') + ' (' + (bob.magic || '-') + ', ' + (bob.source_endian || '-') + '-endian, override=' + (bdiag.override_present ? 'yes' : 'no') + ')'],
				[_('Iav / Imod / Pav / ERC'), (bob.iav != null ? bob.iav : '-') + ' / ' + (bob.imod != null ? bob.imod : '-') + ' / ' + (bob.pav != null ? bob.pav : '-') + ' / ' + (bob.erc != null ? bob.erc : '-')],
				[_('Burst Delay / T0C / T1C / Loop'), (bob.delay != null ? bob.delay : '-') + ' / ' + (bob.t0c != null ? bob.t0c : '-') + ' / ' + (bob.t1c != null ? bob.t1c : '-') + ' / ' + (bob.loop_mode || '-')],
				[_('TX P1 / RX P1 Calibration'), (bob.tx_p1_dbm != null ? bob.tx_p1_dbm + ' dBm (adc ' + bob.tx_pwradc + ')' : 'erased') + ' / ' + (bob.rx_cal && bob.rx_cal[0] ? (bob.rx_cal[0].dbm + ' dBm (rssi ' + bob.rx_cal[0].rssi + ')') : 'erased')]
			]),
			E('div', { 'class': 'cbi-section-node' }, [
				kvInput, ' ', E('label', {}, [saveCb, ' ', _('Persist override')]), ' ', bobSetBtn, ' ', txCalBtn, ' ', txRearmBtn
			]),
			E('h3', _('PPE, WED & QDMA QoS Offload')),
			rows([
				[_('HW Flow Offload / Packet Steering'), 'flow=' + (hw.offload_config && hw.offload_config.flow_offloading) + ' hw=' + (hw.offload_config && hw.offload_config.flow_offloading_hw) + ' rps=' + (hw.offload_config && hw.offload_config.packet_steering)],
				[_('PPE Flows (entries / bind)'), ((off.ppe && off.ppe.entries_lines) || 0) + ' / ' + ((off.ppe && off.ppe.bind_lines) || 0)],
				[_('IRQ Affinity (VPE mask)'), Object.keys(hw.irq_affinity || {}).sort().map(function(k) { return k + '=' + hw.irq_affinity[k].mask; }).join(', ') || '-'],
				[_('Active tc qdisc'), off.tc_qdisc || 'none']
			]),
			E('h3', _('MT7530 Switch Ports & Loop Detection')),
			E('table', { 'class': 'table' }, portRows),
			E('h3', _('FXS1 (Si32192 ProSLIC) & Native SIP')),
			rows([
				[_('Device / SLIC'), (fxs.device_present ? '/dev/en75xx-fxs0' : 'missing') + ' / ' + (fxs.info && fxs.info.slic || '-')],
				[_('Hook / Linefeed / Ringing'), (fxs.state && fxs.state.hook || '-') + ' / ' + (fxs.state && fxs.state.linefeed || '-') + ' / ' + (fxs.state && fxs.state.ringing)],
				[_('SIP Registration / Call'), (fxs.sipd ? ('reg=' + fxs.sipd.registered + ' (' + fxs.sipd.reg_status + '), state=' + fxs.sipd.call_state) : 'stopped')]
			]),
			E('div', { 'class': 'cbi-page-actions' }, [ ringBtn, ' ', stopRingBtn ])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
