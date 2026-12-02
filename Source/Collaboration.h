#pragma once

#include "Daw.h"

/**
    Real-time collaboration over the local network.

    One DAW hosts a session (TCP), others join it. Every edit is sent as a delta: the project
    header plus the XML of only the tracks that changed (the same per-track snapshots the undo
    system uses), and the host is the authority on ordering: it applies each update and relays
    it to every peer, including the sender, so all copies converge on the host's order. When
    two people change the same track at the same time, the later change wins.

    - Each peer creates ids in its own range, so new tracks / clips never collide.
    - Audio files a peer doesn't have are requested from the peer that has them, copied into a
      local cache folder and relinked (paths are translated back when sending).
    - Presence: everyone's name and playhead position are shown to the others.

    Network callbacks only queue messages; all work happens on the message thread in pump()
    (driven by a timer, or called directly by tests).
*/
class Collaboration final : private juce::Timer
{
public:
    explicit Collaboration (Daw&);
    ~Collaboration() override;

    bool host (int port, const juce::String& userName, juce::String& error);
    bool join (const juce::String& hostName, int port, const juce::String& userName, juce::String& error);
    void leave();

    bool isActive() const  { return server != nullptr || ! connections.empty(); }
    bool isHosting() const { return server != nullptr; }
    bool isJoined() const  { return joined; }   // client: received the host's project

    struct Peer { juce::String name; double beat = 0; bool playing = false; juce::uint32 lastSeen = 0; };
    std::vector<Peer> getPeers() const;
    juce::String getStatus() const { return status; }

    /** Handles queued network messages and sends local changes (message thread). */
    void pump();

    std::function<void()> onStateChanged;   // peers / status changed (for the UI)

    /** Where received audio files are stored. */
    juce::File cacheFolder;

private:
    class Connection;
    class Server;

    void timerCallback() override { pump(); }
    void handle (Connection&, const juce::XmlElement&);
    void send (Connection&, const juce::XmlElement&);
    void sendToAll (const juce::XmlElement&, Connection* except = nullptr);
    void sendLocalChanges (bool force);
    std::unique_ptr<juce::XmlElement> makeUpdate (const Daw::UndoState& now, bool full) const;
    void applyUpdate (const juce::XmlElement&, Connection& from);
    void rewritePaths (juce::XmlElement&, bool incoming) const;
    void requestMissingFiles (const juce::XmlElement&, Connection& from);
    void setStatus (const juce::String&);
    void connectionClosed (Connection&);

    Daw& daw;
    std::unique_ptr<Server> server;
    std::vector<std::unique_ptr<Connection>> connections;
    juce::String userName, status;
    bool joined = false;
    int nextTag = 2;   // host = 1

    Daw::UndoState synced;   // the state everyone agreed on last
    bool haveSynced = false;
    int lastCounter = -1;
    juce::uint32 lastPresence = 0;

    std::map<juce::String, Peer> peers;            // by name
    std::map<juce::String, juce::String> aliases;  // original path -> local cache path
    std::set<juce::String> requestedFiles;

    friend class Connection;
    friend class Server;
    JUCE_DECLARE_WEAK_REFERENCEABLE (Collaboration)
};
