/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2023 NUS
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * Authors: Jin Yuze <jinyuze@comp.nus.edu.sg>
 */

#include "ns3/load-balancing-customized.h"

#include "assert.h"
#include "ns3/assert.h"
#include "ns3/event-id.h"
#include "ns3/ipv4-header.h"
#include "ns3/log.h"
#include "ns3/nstime.h"
#include "ns3/object.h"
#include "ns3/packet.h"
#include "ns3/settings.h"
#include "ns3/simulator.h"
#include "ns3/switch-node.h"

NS_LOG_COMPONENT_DEFINE("CustomizedLoadBalancing");

namespace ns3 {

CustomizedLoadBalancing::CustomizedLoadBalancing() {
    m_isToR = false;
    m_switch_id = (uint32_t)-1;

    m_flowletTimeout = Time(10000);
    m_rng.seed(std::chrono::steady_clock::now().time_since_epoch().count());
}

// it defines flowlet's 64bit key (order does not matter)
uint64_t CustomizedLoadBalancing::GetQpKey(uint32_t dip, uint16_t sport, uint16_t dport, uint16_t pg) {
    return ((uint64_t)dip << 32) | ((uint64_t)sport << 16) | (uint64_t)pg | (uint64_t)dport;
}

TypeId CustomizedLoadBalancing::GetTypeId(void) {
    static TypeId tid =
        TypeId("ns3::CustomizedLoadBalancing")
            .SetParent<Object>()
            .AddConstructor<CustomizedLoadBalancing>();

    return tid;
}

uint64_t CustomizedLoadBalancing::GetFlowKey(uint32_t ip1, uint32_t ip2, uint16_t port1, uint16_t port2) {
    
    /** Assume all IP_ADDRESS: 11.X.X.1 */
    assert(((ip1 & 0xff000000) >> 24) == 11);
    assert(((ip2 & 0xff000000) >> 24) == 11);
    assert((ip1 & 0x000000ff) == 1);
    assert((ip2 & 0x000000ff) == 1);

    // The format of this key is:
    // Assume IP1 = 11.X.X.1, IP2 = 11.Y.Y.1, Port1 = P1, Port2 = P2
    // The key is: P1 | (X.X) | P2 | (Y.Y)
    uint64_t ret = 0;
    ret += uint64_t((ip1 & 0x00ffff00) >> 8) + uint64_t((uint32_t)port1 << 16);
    ret = ret << 32;
    ret += uint64_t((ip2 & 0x00ffff00) >> 8) + uint64_t((uint32_t)port2 << 16);
    return ret;
}

uint32_t CustomizedLoadBalancing::DoHash(const uint8_t *key, size_t len, uint32_t seed) {
    uint32_t h = seed;
    if (len > 3) {
        const uint32_t *key_x4 = (const uint32_t *)key;
        size_t i = len >> 2;
        do {
            uint32_t k = *key_x4++;
            k *= 0xcc9e2d51;
            k = (k << 15) | (k >> 17);
            k *= 0x1b873593;
            h ^= k;
            h = (h << 13) | (h >> 19);
            h += (h << 2) + 0xe6546b64;
        } while (--i);
        key = (const uint8_t *)key_x4;
    }
    if (len & 3) {
        size_t i = len & 3;
        uint32_t k = 0;
        key = &key[i - 1];
        do {
            k <<= 8;
            k |= *key--;
        } while (--i);
        k *= 0xcc9e2d51;
        k = (k << 15) | (k >> 17);
        k *= 0x1b873593;
        h ^= k;
    }
    h ^= len;
    h ^= h >> 16;
    h *= 0x85ebca6b;
    h ^= h >> 13;
    h *= 0xc2b2ae35;
    h ^= h >> 16;
    return h;
}

/** CALLBACK: callback functions  */
// This goes to "DoSwitchSend" on switch-node.cc
void CustomizedLoadBalancing::DoSwitchSend(Ptr<Packet> p, CustomHeader& ch, uint32_t outDev, uint32_t qIndex) {
    m_switchSendCallback(p, ch, outDev, qIndex);
}

void CustomizedLoadBalancing::AddQueue(uint32_t outPort, Ptr<QueueBase> queue) {
    if (queue) {
        m_outputQueues[outPort] = queue;
    } else {
        NS_LOG_WARN("Switch(" << m_switch_id << "): AddQueue received null queue for port " << outPort);
    }
}

uint32_t CustomizedLoadBalancing::GetOutPortFromPath(const uint32_t& path, const uint32_t& hopCount) {
    return ((uint8_t*)&path)[hopCount];
}

void CustomizedLoadBalancing::SetSwitchSendCallback(SwitchSendCallback switchSendCallback) {
    m_switchSendCallback = switchSendCallback;
}

void CustomizedLoadBalancing::SetSwitchInfo(bool isToR, uint32_t switch_id) {
    m_isToR = isToR;
    m_switch_id = switch_id;
}

uint32_t CustomizedLoadBalancing::HashBasedRoutingPath(Ptr<Packet> p, CustomHeader ch) {
    auto entry = m_dstIPRouting.find(ch.dip);
    if (entry == m_dstIPRouting.end()) {
        std::cout << "[ERROR] Sw(" << m_switch_id << ")," << PARSE_FIVE_TUPLE(ch)
                  << "Cannot find routing entry for dstToRId:" << ch.dip << std::endl;
        assert(false && "Cannot find routing entry");
    }
    auto &nexthops = entry->second;
    
    // calculate the hash
    union {
        uint8_t u8[4 + 4 + 2 + 2];
        uint32_t u32[3];
    } buf;

    buf.u32[0] = ch.sip;
    buf.u32[1] = ch.dip;

    if (ch.l3Prot == 0x6)
        buf.u32[2] = ch.tcp.sport | ((uint32_t)ch.tcp.dport << 16);
    else if (ch.l3Prot == 0x11)  // XXX RDMA traffic on UDP
        buf.u32[2] = ch.udp.sport | ((uint32_t)ch.udp.dport << 16);
    else if (ch.l3Prot == 0xFC || ch.l3Prot == 0xFD)  // ACK or NACK
        buf.u32[2] = ch.ack.sport | ((uint32_t)ch.ack.dport << 16);
    else {
        std::cout << "[ERROR] Sw(" << m_switch_id << ")," << PARSE_FIVE_TUPLE(ch)
                    << "Cannot support other protoocls than TCP/UDP (l3Prot:" << ch.l3Prot << ")"
                    << std::endl;
        assert(false && "Cannot support other protoocls than TCP/UDP");
    }

    uint32_t hashVal = DoHash(buf.u8, 12, m_hash_seed);

    uint32_t idx = hashVal % nexthops.size();

    // Get the pathID
    auto pathID = nexthops[idx];
    return pathID;
}

void CustomizedLoadBalancing::doECMP(Ptr<Packet> p, CustomHeader ch) {
    // Determine the qIndex, this is for the PFC control
    uint32_t qIndex;

    if (ch.l3Prot == 0xFF || 
        ch.l3Prot == 0xFE || 
        (ch.l3Prot == 0xFD || ch.l3Prot == 0xFC)) {  // QCN or PFC or NACK, go highest priority
        qIndex = 0;
    }else{
        // if TCP, put to queue 1
        // if UDP, put to the queue that is specified in the packet
        qIndex = (ch.l3Prot == 0x06 ? 1 : ch.udp.pg); 
    }

    uint32_t path = HashBasedRoutingPath(p, ch);
    uint32_t outPort = GetOutPortFromPath(path, 0);

    DoSwitchSend(p, ch, outPort, qIndex);
    return;
}

void CustomizedLoadBalancing::RouteInput(Ptr<Packet> p, CustomHeader ch) {
    // Packet arrival time
    Time now = Simulator::Now();

    // Sanity check Misconfig of: 
    //     Settings::hostIp2SwitchId - sip
    //     Settings::hostIp2SwitchId - dip
    assert(Settings::hostIp2SwitchId.find(ch.sip) != Settings::hostIp2SwitchId.end());  
    assert(Settings::hostIp2SwitchId.find(ch.dip) != Settings::hostIp2SwitchId.end());  

    uint32_t srcToRId = Settings::hostIp2SwitchId[ch.sip];
    uint32_t dstToRId = Settings::hostIp2SwitchId[ch.dip];

    /** FILTER: Quickly filter intra-pod traffic */
    if (srcToRId == dstToRId) {
        doECMP(p, ch);
        return;
    }

    // Should not be in the same pod
    assert(srcToRId != dstToRId);  

    /**
     * NOTE: only DATA UDP is handled later
     * because other flows (control packets) are prioritized in network
     * and pass with different utility conditions
     * If they appear here, then just send  
     **/
    if (ch.l3Prot != 0x11) {
        doECMP(p, ch);
        return;
    }

    assert(ch.l3Prot == 0x11 && "Only supports UDP data packets");
    
    // --- START: MODIFIED FLOWLET + JSQ LOGIC ---

    uint32_t chosenOutPort;

    // 1. Get a unique key for this flow
    uint64_t flowKey = GetFlowKey(ch.sip, ch.dip, ch.udp.sport, ch.udp.dport);

    // 2. Check if this is a "hot" flowlet
    auto it = m_flowletTracker.find(flowKey);
    if (it != m_flowletTracker.end() && (now - it->second.second) < m_flowletTimeout)
    {
        // --- HOT FLOWLET ---
        // Flowlet is active. Force packet to the same path to prevent reordering.
        chosenOutPort = it->second.first; // Get the port used last time
        it->second.second = now;          // Update the last seen time
    }
    else
    {
        // --- COLD FLOWLET (OR NEW FLOW) ---
        // Flowlet is new or timed out. Run P2C-JSQ to pick a new path.

        // a. Get all possible next hop paths
        auto entry = m_dstIPRouting.find(ch.dip);
        if (entry == m_dstIPRouting.end()) {
            std::cout << "[ERROR] Sw(" << m_switch_id << ")," << PARSE_FIVE_TUPLE(ch)
                      << "Cannot find routing entry for dstToRId:" << ch.dip << std::endl;
            assert(false && "Cannot find routing entry");
        }
        auto &nexthops = entry->second; 

        // b. If only one path, just use it (no choice)
        if (nexthops.size() <= 1) {
            uint32_t pathID = (nexthops.empty() ? 0 : nexthops[0]); // Handle empty case
            if (pathID == 0 && !nexthops.empty()) {
                 NS_LOG_WARN("PathID is 0, this might be an error.");
            }
            chosenOutPort = GetOutPortFromPath(pathID, 0);
        } 
        // c. Power of Two Choices (JSQ variant)
        else {
            std::uniform_int_distribution<size_t> dist(0, nexthops.size() - 1);
            
            size_t idx1 = dist(m_rng);
            size_t idx2;
            do {
                idx2 = dist(m_rng);
            } while (idx1 == idx2);

            uint32_t outPort1 = GetOutPortFromPath(nexthops[idx1], 0);
            uint32_t outPort2 = GetOutPortFromPath(nexthops[idx2], 0);

            // Get the *current* queue length in bytes
            uint64_t qLen1 = 0;
            uint64_t qLen2 = 0;

            if (m_outputQueues.count(outPort1)) {
                // GetValue() returns the size in bytes or packets, 
                // depending on the queue mode. Assume bytes.
                qLen1 = m_outputQueues[outPort1]->GetCurrentSize().GetValue();
            } else {
                NS_LOG_WARN("Switch(" << m_switch_id << "): No queue registered for port " << outPort1);
            }
            
            if (m_outputQueues.count(outPort2)) {
                qLen2 = m_outputQueues[outPort2]->GetCurrentSize().GetValue();
            } else {
                NS_LOG_WARN("Switch(" << m_switch_id << "): No queue registered for port " << outPort2);
            }

            // Choose the port with the lesser queue length
            if (qLen1 <= qLen2) {
                chosenOutPort = outPort1;
            } else {
                chosenOutPort = outPort2;
            }
        }
        
        // d. Store this new decision in the tracker
        m_flowletTracker[flowKey] = {chosenOutPort, now};
    }
    
    // 4. Send the packet
    DoSwitchSend(p, ch, chosenOutPort, ch.udp.pg);
    return;
    
    // --- END: MODIFIED FLOWLET + JSQ LOGIC ---
}

}  // namespace ns3