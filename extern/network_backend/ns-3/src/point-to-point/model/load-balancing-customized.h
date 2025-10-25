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


#pragma once

#include <arpa/inet.h>

#include <map>
#include <queue>
#include <unordered_map>
#include <vector>
#include <random>
#include <chrono>

#include "ns3/queue.h"
#include "ns3/queue-disc.h"
#include "ns3/address.h"
#include "ns3/callback.h"
#include "ns3/event-id.h"
#include "ns3/net-device.h"
#include "ns3/object.h"
#include "ns3/packet.h"
#include "ns3/ptr.h"
#include "ns3/settings.h"
#include "ns3/simulator.h"
#include "ns3/tag.h"

namespace ns3 {

struct pair_hash {
    template <class T1, class T2>
    std::size_t operator()(const std::pair<T1, T2>& pair) const {
        return std::hash<T1>()(pair.first) ^ std::hash<T2>()(pair.second);
    }
};

/**
 * @brief KwisatzRouting object is created for each ToR Switch
 */
class CustomizedLoadBalancing : public Object {
    friend class SwitchMmu;
    friend class SwitchNode;

   public:
    CustomizedLoadBalancing();

    /* static */
    static TypeId GetTypeId(void);
    static uint64_t GetQpKey(uint32_t dip, uint16_t sport, uint16_t dport, uint16_t pg);              // same as in rdma_hw.cc
    // static uint32_t GetOutPortFromPath(const uint32_t& path, const uint32_t& hopCount);               // decode outPort from path, given a hop's order
    // static void SetOutPortToPath(uint32_t& path, const uint32_t& hopCount, const uint32_t& outPort);  // encode outPort to path

    static uint64_t GetFlowKey(uint32_t ip1, uint32_t ip2, uint16_t port1, uint16_t port2); // hashkey (4-tuple)
    static uint32_t DoHash(const uint8_t* key, size_t len, uint32_t seed); // hash function

    /* main function */
    void RouteInput(Ptr<Packet> p, CustomHeader ch);

    void doECMP(Ptr<Packet> p, CustomHeader ch);

    // topological info (should be initialized in the beginning)
    std::unordered_map<uint32_t, std::vector<uint32_t>> m_dstToRRouting;  // routing table (ToRId -> pathId) (stable)
    std::unordered_map<uint32_t, std::vector<uint32_t>> m_dstIPRouting; // routing table (dip -> nexthops) (stable)

    /* SET functions */
    void SetConstants(Time dreTime, Time agingTime, Time flowletTimeout, uint32_t quantizeBit, double alpha);
    void SetSwitchInfo(bool isToR, uint32_t switch_id);
    void SetLinkCapacity(uint32_t outPort, uint64_t bitRate);
    void SetAgingTime(Time agingTime);

    /*-----CALLBACK------*/
    void DoSwitchSend(Ptr<Packet> p, CustomHeader& ch, uint32_t outDev, uint32_t qIndex);  // TxToR and Agg/CoreSw
    void DoSwitchSendToDev(Ptr<Packet> p, CustomHeader& ch);  // only at RxToR
    typedef Callback<void, Ptr<Packet>, CustomHeader&, uint32_t, uint32_t> SwitchSendCallback;
    typedef Callback<void, Ptr<Packet>, CustomHeader&> SwitchSendToDevCallback;
    void SetSwitchSendCallback(SwitchSendCallback switchSendCallback);  // set callback
    void SetSwitchSendToDevCallback(
        SwitchSendToDevCallback switchSendToDevCallback);  // set callback
    /*-----------*/

    /**
     * @brief Called from SwitchNode to register an output port's queue.
     */
    void AddQueue(uint32_t outPort, Ptr<QueueBase> queue);

    uint32_t GetOutPortFromPath(const uint32_t& path, const uint32_t& hopCount);

    uint32_t HashBasedRoutingPath(Ptr<Packet> p, CustomHeader ch);
   private:
       // callback
    SwitchSendCallback m_switchSendCallback;  // bound to SwitchNode::SwitchSend (for Request/UDP)
    SwitchSendToDevCallback
        m_switchSendToDevCallback;  // bound to SwitchNode::SendToDevContinue (for Probe, Reply)
    uint32_t m_hash_seed = 0xdeadbeef;

   // topology parameters
    bool m_isToR;          // is ToR (leaf)
    uint32_t m_switch_id;  // switch's nodeID

    /*----Customization----*/
    // P2C related
    std::mt19937 m_rng;
    // Flowlet related
    Time m_flowletTimeout;
    std::unordered_map<uint64_t, std::pair<uint32_t, Time>> m_flowletTracker; // {flowKey: {pathID, lastPacketTime}}
    std::unordered_map<uint32_t, Ptr<QueueBase>> m_outputQueues; // {outPort: Ptr to the actual output queue}
    /*-----------*/
};

}  // namespace ns3