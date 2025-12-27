<?php

namespace RESTAPI\Models;

use RESTAPI\Core\Model;
use RESTAPI\Fields\InterfaceField;
use RESTAPI\Fields\IntegerField;
use RESTAPI\Fields\ObjectField;
use RESTAPI\Fields\StringField;

/**
 * Defines a Model that represents a real-time traffic graph snapshot for a single interface.
 *
 * This model is intended to back the pfSense "Status > Traffic Graph" style output (graph counters + a host table).
 * Clients are expected to poll this endpoint and draw graphs client-side.
 */
class TrafficGraph extends Model {
    public InterfaceField $interface;
    public StringField $traffic_sort;
    public StringField $host_filter;
    public StringField $display;
    public IntegerField $host_limit;

    public IntegerField $timestamp;
    public IntegerField $in_bytes;
    public IntegerField $out_bytes;
    public IntegerField $in_packets;
    public IntegerField $out_packets;

    public IntegerField $sample_interval;
    public IntegerField $in_bps;
    public IntegerField $out_bps;

    public ObjectField $hosts;

    public function __construct(mixed $id = null, mixed $parent_id = null, mixed $data = [], ...$options) {
        $this->internal_callable = 'get_snapshot_internal';

        $this->interface = new InterfaceField(
            allow_null: true,
            representation_only: true,
            help_text: 'The interface to use as the traffic source.',
        );

        // NOTE: We intentionally avoid using `sort_by` because it is reserved as a common control parameter.
        $this->traffic_sort = new StringField(
            default: 'in',
            choices: [
                'in' => 'Bandwidth In',
                'out' => 'Bandwidth Out',
            ],
            representation_only: true,
            help_text: 'Which direction to use when sorting the host table.',
        );

        $this->host_filter = new StringField(
            default: 'local',
            choices: [
                'local' => 'Local',
                'remote' => 'Remote',
                'all' => 'All',
            ],
            representation_only: true,
            help_text: 'Which type of hosts to display in the table.',
        );

        $this->display = new StringField(
            default: 'ip',
            choices: [
                'ip' => 'IP Address',
                'hostname' => 'Host Name',
                'description' => 'Description',
                'fqdn' => 'FQDN',
            ],
            representation_only: true,
            help_text: 'Controls the display label for hosts in the table.',
        );

        $this->host_limit = new IntegerField(
            default: 25,
            minimum: 1,
            maximum: 250,
            representation_only: true,
            help_text: 'Maximum number of hosts returned in the table.',
        );

        $this->timestamp = new IntegerField(read_only: true, help_text: 'Snapshot timestamp (unix epoch seconds).');
        $this->in_bytes = new IntegerField(read_only: true, help_text: 'Total inbound bytes on the interface.');
        $this->out_bytes = new IntegerField(read_only: true, help_text: 'Total outbound bytes on the interface.');
        $this->in_packets = new IntegerField(read_only: true, help_text: 'Total inbound packets on the interface.');
        $this->out_packets = new IntegerField(read_only: true, help_text: 'Total outbound packets on the interface.');

        $this->sample_interval = new IntegerField(
            read_only: true,
            help_text: 'Seconds since the previous snapshot used to compute rates (0 when unavailable).',
        );
        $this->in_bps = new IntegerField(read_only: true, help_text: 'Approximate inbound bits per second.');
        $this->out_bps = new IntegerField(read_only: true, help_text: 'Approximate outbound bits per second.');

        $this->hosts = new ObjectField(
            read_only: true,
            allow_null: true,
            help_text: 'Map of host IPs to traffic counters and display labels. Keys are IP addresses.',
        );

        parent::__construct($id, $parent_id, $data, ...$options);
    }

    /**
     * Build a real-time snapshot. This method is used as the internal callable.
     */
    protected function get_snapshot_internal(): array {
        $if_id = $this->get_selected_interface_id();
        $real_if = function_exists('get_real_interface') ? (get_real_interface($if_id) ?: $if_id) : $if_id;

        $if_info = function_exists('get_interface_info') ? get_interface_info($if_id) : [];

        $now = time();
        $in_bytes = (int) ($if_info['inbytes'] ?? 0);
        $out_bytes = (int) ($if_info['outbytes'] ?? 0);
        $in_packets = (int) ($if_info['inpkts'] ?? 0);
        $out_packets = (int) ($if_info['outpkts'] ?? 0);

        [$interval, $in_bps, $out_bps] = $this->calculate_rates(
            real_if: $real_if,
            now: $now,
            in_bytes: $in_bytes,
            out_bytes: $out_bytes,
        );

        $hosts = $this->build_hosts_table(if_id: $if_id, real_if: $real_if);

        return [
            // Echo request parameters in the response
            'interface' => $if_id,
            'traffic_sort' => $this->traffic_sort->value,
            'host_filter' => $this->host_filter->value,
            'display' => $this->display->value,
            'host_limit' => (int) $this->host_limit->value,

            // Snapshot values
            'timestamp' => $now,
            'in_bytes' => $in_bytes,
            'out_bytes' => $out_bytes,
            'in_packets' => $in_packets,
            'out_packets' => $out_packets,
            'sample_interval' => $interval,
            'in_bps' => $in_bps,
            'out_bps' => $out_bps,
            'hosts' => $hosts,
        ];
    }

    private function get_selected_interface_id(): string {
        // Convert the interface from representation to internal (interface ID) if provided.
        $if_id = $this->interface->value ? $this->interface->to_internal() : null;

        if (is_string($if_id) and $if_id !== '') {
            return $if_id;
        }

        // Default to the first configured interface.
        if (function_exists('get_configured_interface_with_descr')) {
            $if_descrs = get_configured_interface_with_descr(true);
            $default_if = array_key_first($if_descrs);
            if ($default_if) {
                return $default_if;
            }
        }

        // Final fallback used when running outside pfSense context.
        return 'wan';
    }

    /**
     * Computes approximate rates using the previous snapshot stored in /tmp.
     *
     * @return array{0:int,1:int,2:int} [intervalSeconds, inBitsPerSecond, outBitsPerSecond]
     */
    private function calculate_rates(string $real_if, int $now, int $in_bytes, int $out_bytes): array {
        $state_file = '/tmp/pfrest_trafficgraph_' . preg_replace('/[^a-zA-Z0-9_\-\.]/', '_', $real_if) . '.json';

        $interval = 0;
        $in_bps = 0;
        $out_bps = 0;

        $prev = null;
        if (is_readable($state_file)) {
            $raw = @file_get_contents($state_file);
            if (is_string($raw) and $raw !== '') {
                $decoded = json_decode($raw, true);
                if (is_array($decoded)) {
                    $prev = $decoded;
                }
            }
        }

        if (is_array($prev) and isset($prev['timestamp'], $prev['in_bytes'], $prev['out_bytes'])) {
            $prev_ts = (int) $prev['timestamp'];
            $prev_in = (int) $prev['in_bytes'];
            $prev_out = (int) $prev['out_bytes'];

            $interval = max(0, $now - $prev_ts);
            if ($interval > 0) {
                $delta_in = max(0, $in_bytes - $prev_in);
                $delta_out = max(0, $out_bytes - $prev_out);

                // Convert bytes/sec to bits/sec
                $in_bps = (int) floor(($delta_in / $interval) * 8);
                $out_bps = (int) floor(($delta_out / $interval) * 8);
            }
        }

        // Persist current sample for next call (best-effort).
        @file_put_contents(
            $state_file,
            json_encode([
                'timestamp' => $now,
                'in_bytes' => $in_bytes,
                'out_bytes' => $out_bytes,
            ]),
        );

        return [$interval, $in_bps, $out_bps];
    }

    /**
     * Builds a host "glimpse" table using pf state counters.
     *
     * @return array|null Associative array keyed by IP.
     */
    private function build_hosts_table(string $if_id, string $real_if): ?array {
        if (!function_exists('pfSense_get_pf_states')) {
            return null;
        }

        $subnet_cidr = $this->get_interface_primary_subnet_cidr($if_id);
        $filter_mode = (string) ($this->host_filter->value ?? 'local');
        $sort_mode = (string) ($this->traffic_sort->value ?? 'in');
        $display_mode = (string) ($this->display->value ?? 'ip');
        $limit = (int) ($this->host_limit->value ?? 25);

        $states = pfSense_get_pf_states();
        if (!is_array($states)) {
            return null;
        }

        $totals = [];

        foreach ($states as $state) {
            if (!is_array($state)) {
                continue;
            }

            $state_if = (string) ($state['if'] ?? '');
            if ($state_if !== '' and $state_if !== $real_if) {
                continue;
            }

            $src = (string) ($state['src'] ?? '');
            $dst = (string) ($state['dst'] ?? '');
            $src_ip = $this->extract_ipv4($src);
            $dst_ip = $this->extract_ipv4($dst);

            if (!$src_ip or !$dst_ip) {
                continue;
            }

            $bytes_in = (int) ($state['bytes in'] ?? 0);
            $bytes_out = (int) ($state['bytes out'] ?? 0);
            $bytes_total = (int) ($state['bytes total'] ?? $bytes_in + $bytes_out);

            $src_is_local = $subnet_cidr ? $this->ip_in_subnet($src_ip, $subnet_cidr) : null;
            $dst_is_local = $subnet_cidr ? $this->ip_in_subnet($dst_ip, $subnet_cidr) : null;

            $ips_to_count = [];
            if ($filter_mode === 'local') {
                if ($src_is_local) {
                    $ips_to_count[] = $src_ip;
                }
                if ($dst_is_local) {
                    $ips_to_count[] = $dst_ip;
                }
            } elseif ($filter_mode === 'remote') {
                if ($src_is_local and !$dst_is_local) {
                    $ips_to_count[] = $dst_ip;
                } elseif ($dst_is_local and !$src_is_local) {
                    $ips_to_count[] = $src_ip;
                }
            } else {
                // all
                $ips_to_count[] = $src_ip;
                $ips_to_count[] = $dst_ip;
            }

            foreach ($ips_to_count as $ip) {
                if (!isset($totals[$ip])) {
                    $totals[$ip] = [
                        'bytes_in' => 0,
                        'bytes_out' => 0,
                        'bytes_total' => 0,
                    ];
                }
                $totals[$ip]['bytes_in'] += $bytes_in;
                $totals[$ip]['bytes_out'] += $bytes_out;
                $totals[$ip]['bytes_total'] += $bytes_total;
            }
        }

        if (!$totals) {
            return [];
        }

        uasort($totals, function ($a, $b) use ($sort_mode) {
            $a_val = (int) ($sort_mode === 'out' ? $a['bytes_out'] ?? 0 : $a['bytes_in'] ?? 0);
            $b_val = (int) ($sort_mode === 'out' ? $b['bytes_out'] ?? 0 : $b['bytes_in'] ?? 0);
            return $b_val <=> $a_val;
        });

        $totals = array_slice($totals, 0, $limit, true);

        // Add display label
        $result = [];
        foreach ($totals as $ip => $counts) {
            $result[$ip] = [
                'label' => $this->get_host_label($ip, $display_mode),
                'bytes_in' => (int) ($counts['bytes_in'] ?? 0),
                'bytes_out' => (int) ($counts['bytes_out'] ?? 0),
                'bytes_total' => (int) ($counts['bytes_total'] ?? 0),
            ];
        }

        return $result;
    }

    private function get_interface_primary_subnet_cidr(string $if_id): ?string {
        if (!function_exists('get_interface_info')) {
            return null;
        }

        $info = get_interface_info($if_id);
        $ip = $info['ipaddr'] ?? null;
        $subnet = $info['subnet'] ?? null;

        if (!is_string($ip) or $ip === '' or !is_numeric($subnet)) {
            return null;
        }

        return $ip . '/' . ((int) $subnet);
    }

    private function ip_in_subnet(string $ip, string $cidr): bool {
        if (function_exists('ip_in_subnet')) {
            return (bool) ip_in_subnet($ip, $cidr);
        }

        // Fallback (very basic) if pfSense helper is not available.
        [$network, $mask] = explode('/', $cidr);
        $mask = (int) $mask;
        $ip_long = ip2long($ip);
        $net_long = ip2long($network);
        if ($ip_long === false or $net_long === false) {
            return false;
        }
        $mask_long = $mask === 0 ? 0 : -1 << 32 - $mask;
        return ($ip_long & $mask_long) === ($net_long & $mask_long);
    }

    private function extract_ipv4(string $value): ?string {
        $value = trim($value);

        // Direct IPv4
        if (filter_var($value, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4)) {
            return $value;
        }

        // IPv4:port
        if (str_contains($value, ':')) {
            $parts = explode(':', $value);
            $last = end($parts);
            if ($last !== false and ctype_digit((string) $last)) {
                array_pop($parts);
                $maybe_ip = implode(':', $parts);
                if (filter_var($maybe_ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4)) {
                    return $maybe_ip;
                }
            }
        }

        return null;
    }

    private function get_host_label(string $ip, string $display_mode): string {
        if ($display_mode === 'ip') {
            return $ip;
        }

        [$hostname, $fqdn, $description] = $this->lookup_host_metadata($ip);

        return match ($display_mode) {
            'hostname' => $hostname ?: $ip,
            'description' => $description ?: $ip,
            'fqdn' => $fqdn ?: ($hostname ?: $ip),
            default => $ip,
        };
    }

    /**
     * Best-effort lookup of hostname / fqdn / description for an IP using pfSense config data and reverse DNS.
     *
     * @return array{0:?string,1:?string,2:?string} [hostname, fqdn, description]
     */
    private function lookup_host_metadata(string $ip): array {
        global $config;

        $hostname = null;
        $fqdn = null;
        $description = null;

        // DHCP static mappings: $config['dhcpd'][<if>]['staticmap'][...] typically includes ipaddr/hostname/descr.
        if (isset($config['dhcpd']) and is_array($config['dhcpd'])) {
            foreach ($config['dhcpd'] as $dhcp_if) {
                if (!is_array($dhcp_if) or !isset($dhcp_if['staticmap']) or !is_array($dhcp_if['staticmap'])) {
                    continue;
                }
                foreach ($dhcp_if['staticmap'] as $map) {
                    if (!is_array($map)) {
                        continue;
                    }
                    if (($map['ipaddr'] ?? null) === $ip) {
                        $hostname = $hostname ?: $map['hostname'] ?? null;
                        $description = $description ?: $map['descr'] ?? null;
                        break 2;
                    }
                }
            }
        }

        // DNS Resolver host overrides (Unbound)
        if (isset($config['unbound']['host']) and is_array($config['unbound']['host'])) {
            foreach ($config['unbound']['host'] as $host) {
                if (!is_array($host)) {
                    continue;
                }
                $host_ip = $host['ip'] ?? ($host['ipaddr'] ?? null);
                if ($host_ip !== $ip) {
                    continue;
                }

                $h = $host['host'] ?? null;
                $d = $host['domain'] ?? null;
                $hostname = $hostname ?: $h;
                $description = $description ?: $host['descr'] ?? null;

                if ($h and $d) {
                    $fqdn = $fqdn ?: $h . '.' . $d;
                }
                break;
            }
        }

        // Reverse DNS fallback
        if (!$fqdn and function_exists('gethostbyaddr')) {
            $rdns = @gethostbyaddr($ip);
            if (is_string($rdns) and $rdns !== '' and $rdns !== $ip) {
                $fqdn = $fqdn ?: $rdns;
                $hostname = $hostname ?: explode('.', $rdns)[0];
            }
        }

        return [
            $hostname ? (string) $hostname : null,
            $fqdn ? (string) $fqdn : null,
            $description ? (string) $description : null,
        ];
    }
}
