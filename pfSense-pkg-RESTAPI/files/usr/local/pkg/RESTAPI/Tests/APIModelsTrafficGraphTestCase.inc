<?php

namespace RESTAPI\Tests;

use RESTAPI\Core\TestCase;
use RESTAPI\Models\TrafficGraph;

class APIModelsTrafficGraphTestCase extends TestCase {
    /**
     * Checks that we can correctly read traffic graph snapshot data for an interface
     */
    public function test_read_traffic_graph_snapshot(): void {
        # Create a TrafficGraph instance for the WAN interface
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan']);

        # Ensure the snapshot data contains the expected fields
        $this->assert_is_not_empty($traffic_graph->interface->value);
        $this->assert_equals($traffic_graph->traffic_sort->value, 'in');
        $this->assert_equals($traffic_graph->host_filter->value, 'local');
        $this->assert_equals($traffic_graph->display->value, 'ip');
        $this->assert_equals($traffic_graph->host_limit->value, 25);

        # Read the snapshot to verify it populates correctly
        $traffic_graph->from_internal();

        # Verify timestamp is set
        $this->assert_is_not_empty($traffic_graph->timestamp->value);
        $this->assert_is_greater_than_or_equal($traffic_graph->timestamp->value, time() - 5);

        # Verify byte counters exist (may be 0 on a fresh interface)
        $this->assert_is_not_empty($traffic_graph->in_bytes->value ?? 0);
        $this->assert_is_not_empty($traffic_graph->out_bytes->value ?? 0);

        # Verify packet counters exist
        $this->assert_is_not_empty($traffic_graph->in_packets->value ?? 0);
        $this->assert_is_not_empty($traffic_graph->out_packets->value ?? 0);

        # Verify rate fields exist (may be 0 on first call)
        $this->assert_is_not_empty($traffic_graph->sample_interval->value ?? 0);
        $this->assert_is_not_empty($traffic_graph->in_bps->value ?? 0);
        $this->assert_is_not_empty($traffic_graph->out_bps->value ?? 0);
    }

    /**
     * Checks that traffic sorting parameter works correctly
     */
    public function test_traffic_sort_parameter(): void {
        # Test with 'out' sort direction
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'traffic_sort' => 'out']);
        $this->assert_equals($traffic_graph->traffic_sort->value, 'out');

        # Test with 'in' sort direction
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'traffic_sort' => 'in']);
        $this->assert_equals($traffic_graph->traffic_sort->value, 'in');
    }

    /**
     * Checks that host filter parameter works correctly
     */
    public function test_host_filter_parameter(): void {
        # Test 'local' filter
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_filter' => 'local']);
        $this->assert_equals($traffic_graph->host_filter->value, 'local');

        # Test 'remote' filter
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_filter' => 'remote']);
        $this->assert_equals($traffic_graph->host_filter->value, 'remote');

        # Test 'all' filter
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_filter' => 'all']);
        $this->assert_equals($traffic_graph->host_filter->value, 'all');
    }

    /**
     * Checks that display parameter works correctly
     */
    public function test_display_parameter(): void {
        # Test 'ip' display mode
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'display' => 'ip']);
        $this->assert_equals($traffic_graph->display->value, 'ip');

        # Test 'hostname' display mode
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'display' => 'hostname']);
        $this->assert_equals($traffic_graph->display->value, 'hostname');

        # Test 'description' display mode
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'display' => 'description']);
        $this->assert_equals($traffic_graph->display->value, 'description');

        # Test 'fqdn' display mode
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'display' => 'fqdn']);
        $this->assert_equals($traffic_graph->display->value, 'fqdn');
    }

    /**
     * Checks that host limit parameter works correctly
     */
    public function test_host_limit_parameter(): void {
        # Test with custom host limit
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_limit' => 50]);
        $this->assert_equals($traffic_graph->host_limit->value, 50);

        # Test with minimum host limit
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_limit' => 1]);
        $this->assert_equals($traffic_graph->host_limit->value, 1);

        # Test with maximum host limit
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan', 'host_limit' => 250]);
        $this->assert_equals($traffic_graph->host_limit->value, 250);
    }

    /**
     * Checks that hosts table is properly formatted when available
     */
    public function test_hosts_table_structure(): void {
        # Create a TrafficGraph instance and read snapshot
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan']);
        $traffic_graph->from_internal();

        # If hosts data is present, verify structure
        if ($traffic_graph->hosts->value !== null) {
            $this->assert_is_not_empty($traffic_graph->hosts->value);

            # Check that hosts is an array/object
            $hosts = $traffic_graph->hosts->value;
            if (is_array($hosts) && !empty($hosts)) {
                # Get first host entry
                $first_host = reset($hosts);

                # Verify expected fields exist in host entry
                $this->assert_is_true(isset($first_host['label']));
                $this->assert_is_true(isset($first_host['bytes_in']));
                $this->assert_is_true(isset($first_host['bytes_out']));
                $this->assert_is_true(isset($first_host['bytes_total']));
            }
        }
    }

    /**
     * Checks that rate calculation works across multiple snapshots
     */
    public function test_rate_calculation_across_snapshots(): void {
        # Take first snapshot
        $traffic_graph = new TrafficGraph(data: ['interface' => 'wan']);
        $traffic_graph->from_internal();
        $first_interval = $traffic_graph->sample_interval->value;

        # First snapshot should have interval of 0 (no previous data)
        $this->assert_equals($first_interval, 0);

        # Wait a moment then take second snapshot
        sleep(2);

        $traffic_graph2 = new TrafficGraph(data: ['interface' => 'wan']);
        $traffic_graph2->from_internal();
        $second_interval = $traffic_graph2->sample_interval->value;

        # Second snapshot should have a non-zero interval
        $this->assert_is_greater_than($second_interval, 0);
        $this->assert_is_less_than_or_equal($second_interval, 5);
    }

    /**
     * Checks that default interface is used when none is specified
     */
    public function test_default_interface_selection(): void {
        # Create TrafficGraph without specifying interface
        $traffic_graph = new TrafficGraph();
        $traffic_graph->from_internal();

        # Verify that some interface was selected and data was populated
        $this->assert_is_not_empty($traffic_graph->interface->value);
        $this->assert_is_not_empty($traffic_graph->timestamp->value);
    }
}
