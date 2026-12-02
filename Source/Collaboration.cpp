#include "Collaboration.h"

namespace
{
    constexpr juce::uint32 magic = 0x4a444157;   // "JDAW"
    constexpr juce::int64 maxFileBytes = 256ll * 1024 * 1024;

    juce::MemoryBlock encode (const juce::XmlElement& x)
    {
        const auto s = x.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
        return { s.toRawUTF8(), s.getNumBytesAsUTF8() };
    }
}

//==============================================================================
class Collaboration::Connection final : public juce::InterprocessConnection
{
public:
    explicit Connection (Collaboration& o) : juce::InterprocessConnection (false, magic), owner (o) {}
    ~Connection() override { disconnect(); }

    void connectionMade() override {}
    void connectionLost() override { lost = true; }
    void messageReceived (const juce::MemoryBlock& mb) override
    {
        auto xml = juce::parseXML (mb.toString());
        if (xml == nullptr) return;
        const juce::ScopedLock sl (lock);
        inbox.push_back (std::move (xml));
    }

    std::vector<std::unique_ptr<juce::XmlElement>> takeInbox()
    {
        const juce::ScopedLock sl (lock);
        return std::exchange (inbox, {});
    }

    Collaboration& owner;
    juce::String peerName;
    std::atomic<bool> lost { false };

private:
    juce::CriticalSection lock;
    std::vector<std::unique_ptr<juce::XmlElement>> inbox;
};

class Collaboration::Server final : public juce::InterprocessConnectionServer
{
public:
    explicit Server (Collaboration& o) : owner (o) {}
    ~Server() override { stop(); }

    juce::InterprocessConnection* createConnectionObject() override
    {
        // called on the server thread: hand the connection to the message thread
        auto c = std::make_unique<Connection> (owner);
        auto* raw = c.get();
        const juce::ScopedLock sl (lock);
        pending.push_back (std::move (c));
        return raw;
    }

    std::vector<std::unique_ptr<Connection>> takePending()
    {
        const juce::ScopedLock sl (lock);
        return std::exchange (pending, {});
    }

private:
    Collaboration& owner;
    juce::CriticalSection lock;
    std::vector<std::unique_ptr<Connection>> pending;
};

//==============================================================================
Collaboration::Collaboration (Daw& d) : daw (d)
{
    cacheFolder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("JuceDAW").getChildFile ("Collaboration Files");
}

Collaboration::~Collaboration() { leave(); }

void Collaboration::setStatus (const juce::String& s)
{
    status = s;
    if (onStateChanged) onStateChanged();
}

bool Collaboration::host (int port, const juce::String& name, juce::String& error)
{
    leave();
    server = std::make_unique<Server> (*this);
    if (! server->beginWaitingForSocket (port))
    {
        server.reset();
        error = "Could not listen on port " + juce::String (port) + " (in use?)";
        return false;
    }
    userName = name.isNotEmpty() ? name : juce::String ("Host");
    nextTag = 2;
    daw.project->setIdTag (1);
    synced = daw.captureState (nullptr);
    haveSynced = true;
    lastCounter = daw.project->changeCounter.load();
    joined = true;
    startTimerHz (20);
    setStatus ("Hosting on port " + juce::String (port) + " - waiting for collaborators");
    return true;
}

bool Collaboration::join (const juce::String& hostName, int port, const juce::String& name, juce::String& error)
{
    leave();
    auto c = std::make_unique<Connection> (*this);
    if (! c->connectToSocket (hostName, port, 3000))
    {
        error = "Could not connect to " + hostName + ":" + juce::String (port);
        return false;
    }
    userName = name.isNotEmpty() ? name : juce::String ("Guest");
    connections.push_back (std::move (c));
    joined = false;
    haveSynced = false;
    juce::XmlElement hello ("HELLO");
    hello.setAttribute ("name", userName);
    send (*connections.front(), hello);
    startTimerHz (20);
    setStatus ("Connecting to " + hostName + "...");
    return true;
}

void Collaboration::leave()
{
    stopTimer();
    server.reset();
    connections.clear();
    peers.clear();
    joined = false;
    haveSynced = false;
    if (daw.project != nullptr) daw.project->setIdTag (0);
    setStatus ("Not connected");
}

std::vector<Collaboration::Peer> Collaboration::getPeers() const
{
    std::vector<Peer> v;
    for (auto& [n, p] : peers) v.push_back (p);
    return v;
}

void Collaboration::send (Connection& c, const juce::XmlElement& x)
{
    if (! c.lost) c.sendMessage (encode (x));
}

void Collaboration::sendToAll (const juce::XmlElement& x, Connection* except)
{
    for (auto& c : connections)
        if (c.get() != except) send (*c, x);
}

//==============================================================================
void Collaboration::pump()
{
    // new clients
    if (server != nullptr)
        for (auto& c : server->takePending())
            connections.push_back (std::move (c));

    // a local edit must reach the host before we apply anything from it
    sendLocalChanges (false);

    for (size_t i = 0; i < connections.size(); ++i)
    {
        auto& c = *connections[i];
        for (auto& msg : c.takeInbox())
            handle (c, *msg);
    }

    for (size_t i = 0; i < connections.size();)
    {
        if (connections[i]->lost)
        {
            connectionClosed (*connections[i]);
            if (i < connections.size()) connections.erase (connections.begin() + (long) i);
            continue;
        }
        ++i;
    }

    // presence, a few times a second
    const auto now = juce::Time::getMillisecondCounter();
    if (joined && now - lastPresence > 250)
    {
        lastPresence = now;
        juce::XmlElement p ("PRESENCE");
        p.setAttribute ("name", userName);
        p.setAttribute ("beat", daw.engine->getPosition());
        p.setAttribute ("playing", daw.engine->isPlaying());
        sendToAll (p);
        bool changed = false;
        for (auto it = peers.begin(); it != peers.end();)
        {
            if (now - it->second.lastSeen > 4000) { it = peers.erase (it); changed = true; }
            else ++it;
        }
        if (changed && onStateChanged) onStateChanged();
    }
}

void Collaboration::connectionClosed (Connection& c)
{
    if (c.peerName.isNotEmpty()) peers.erase (c.peerName);
    if (server == nullptr)
    {
        // we were a client: the host went away
        stopTimer();
        joined = false;
        daw.project->setIdTag (0);
        peers.clear();
        setStatus ("The host ended the session (your copy of the project is kept)");
        return;
    }
    setStatus (c.peerName.isNotEmpty() ? c.peerName + " left" : "A collaborator disconnected");
}

void Collaboration::sendLocalChanges (bool force)
{
    if (! haveSynced || ! joined) return;
    const int counter = daw.project->changeCounter.load();
    if (! force && counter == lastCounter) return;
    lastCounter = counter;

    auto now = daw.captureState (&synced);
    auto update = makeUpdate (now, false);
    synced = std::move (now);
    if (update == nullptr) return;

    if (server != nullptr) sendToAll (*update);
    else if (! connections.empty()) send (*connections.front(), *update);
}

std::unique_ptr<juce::XmlElement> Collaboration::makeUpdate (const Daw::UndoState& now, bool full) const
{
    auto u = std::make_unique<juce::XmlElement> ("UPDATE");
    bool any = full;
    const auto headerText = now.header->toString (juce::XmlElement::TextFormat().singleLine());
    if (! haveSynced || headerText != synced.header->toString (juce::XmlElement::TextFormat().singleLine())) any = true;

    juce::StringArray order;
    for (size_t i = 0; i < now.tracks.size(); ++i)
    {
        order.add (juce::String ((juce::int64) now.tracks[i].first));
        bool same = false;
        if (! full)
            for (size_t j = 0; j < synced.tracks.size(); ++j)
                if (synced.tracks[j].first == now.tracks[i].first) { same = synced.hashes[j] == now.hashes[i]; break; }
        if (! same)
        {
            auto tx = std::make_unique<juce::XmlElement> (*now.tracks[i].second);
            rewritePaths (*tx, false);
            u->addChildElement (tx.release());
            any = true;
        }
    }
    if (! full && order.size() != (int) synced.tracks.size()) any = true;
    if (! full && ! any)
        for (size_t i = 0; i < now.tracks.size(); ++i)
            if (i >= synced.tracks.size() || synced.tracks[i].first != now.tracks[i].first) { any = true; break; }
    if (! any) return nullptr;

    auto header = std::make_unique<juce::XmlElement> (*now.header);
    header->setTagName ("HEADER");
    u->addChildElement (header.release());
    u->setAttribute ("order", order.joinIntoString (","));
    return u;
}

void Collaboration::applyUpdate (const juce::XmlElement& u, Connection& from)
{
    auto current = daw.captureState (&synced);
    Daw::UndoState target;
    if (auto* hx = u.getChildByName ("HEADER"))
    {
        auto h = std::make_shared<juce::XmlElement> (*hx);
        h->setTagName (current.header->getTagName());
        target.header = h;
    }
    else target.header = current.header;

    std::map<juce::uint32, const juce::XmlElement*> incoming;
    for (auto* tx : u.getChildWithTagNameIterator ("TRACK"))
        incoming[(juce::uint32) tx->getIntAttribute ("id")] = tx;

    for (auto& idText : juce::StringArray::fromTokens (u.getStringAttribute ("order"), ",", {}))
    {
        const auto id = (juce::uint32) idText.getLargeIntValue();
        if (auto it = incoming.find (id); it != incoming.end())
        {
            auto tx = std::make_shared<juce::XmlElement> (*it->second);
            rewritePaths (*tx, true);
            target.tracks.push_back ({ id, tx });
            target.hashes.push_back (Daw::hashTrackXml (*tx));
        }
        else
            for (size_t j = 0; j < current.tracks.size(); ++j)
                if (current.tracks[j].first == id)
                {
                    target.tracks.push_back (current.tracks[j]);
                    target.hashes.push_back (current.hashes[j]);
                    break;
                }
    }

    const auto tag = daw.project->getIdTag();
    daw.applyExternalState (target);
    daw.project->setIdTag (tag);   // keep our own id range (setIdTag rescans the counter)
    synced = daw.captureState (&target);
    haveSynced = true;
    lastCounter = daw.project->changeCounter.load();
    requestMissingFiles (u, from);
}

void Collaboration::rewritePaths (juce::XmlElement& x, bool incoming) const
{
    for (auto* attr : { "file", "freezeFile" })
        if (x.hasAttribute (attr))
        {
            const auto path = x.getStringAttribute (attr);
            if (incoming)
            {
                if (auto it = aliases.find (path); it != aliases.end() && ! juce::File (path).existsAsFile())
                    x.setAttribute (attr, it->second);
            }
            else
                for (auto& [original, local] : aliases)
                    if (local == path) { x.setAttribute (attr, original); break; }
        }
    for (auto* child : x.getChildIterator()) rewritePaths (*child, incoming);
}

void Collaboration::requestMissingFiles (const juce::XmlElement& u, Connection& from)
{
    std::function<void (const juce::XmlElement&)> scan = [&] (const juce::XmlElement& x)
    {
        for (auto* attr : { "file", "freezeFile" })
            if (x.hasAttribute (attr))
            {
                const auto path = x.getStringAttribute (attr);
                if (path.isNotEmpty() && ! juce::File (path).existsAsFile() && aliases.count (path) == 0 && requestedFiles.insert (path).second)
                {
                    juce::XmlElement req ("FILE_REQ");
                    req.setAttribute ("path", path);
                    send (from, req);
                }
            }
        for (auto* child : x.getChildIterator()) scan (*child);
    };
    scan (u);
}

void Collaboration::handle (Connection& c, const juce::XmlElement& msg)
{
    if (msg.hasTagName ("HELLO") && server != nullptr)
    {
        c.peerName = msg.getStringAttribute ("name", "Guest");
        // unique names keep the presence list readable
        for (int n = 2; peers.count (c.peerName) > 0 || c.peerName == userName; ++n)
            c.peerName = msg.getStringAttribute ("name", "Guest") + " " + juce::String (n);
        juce::XmlElement welcome ("WELCOME");
        welcome.setAttribute ("tag", juce::jmin (127, nextTag++));
        welcome.setAttribute ("name", c.peerName);
        welcome.setAttribute ("host", userName);
        sendLocalChanges (false);
        if (auto full = makeUpdate (synced, true)) welcome.addChildElement (full.release());
        send (c, welcome);
        peers[c.peerName] = { c.peerName, 0.0, false, juce::Time::getMillisecondCounter() };
        setStatus (c.peerName + " joined");
    }
    else if (msg.hasTagName ("WELCOME"))
    {
        userName = msg.getStringAttribute ("name", userName);
        if (auto* u = msg.getChildByName ("UPDATE"))
        {
            daw.clearHistory();   // the host's project replaces ours
            applyUpdate (*u, c);
        }
        daw.project->setIdTag ((juce::uint32) msg.getIntAttribute ("tag", 2));
        joined = true;
        daw.dirty = false;
        setStatus ("Joined " + msg.getStringAttribute ("host") + "'s session as " + userName);
    }
    else if (msg.hasTagName ("UPDATE"))
    {
        applyUpdate (msg, c);
        if (server != nullptr) sendToAll (msg);   // the host orders updates: relay to everyone, sender included
    }
    else if (msg.hasTagName ("PRESENCE"))
    {
        const auto name = msg.getStringAttribute ("name");
        if (name.isEmpty() || name == userName) return;
        const bool isNew = peers.count (name) == 0;
        peers[name] = { name, msg.getDoubleAttribute ("beat"), msg.getBoolAttribute ("playing"), juce::Time::getMillisecondCounter() };
        if (server != nullptr) sendToAll (msg, &c);
        if (isNew && onStateChanged) onStateChanged();
    }
    else if (msg.hasTagName ("FILE_REQ"))
    {
        juce::File f (msg.getStringAttribute ("path"));
        // a path we only know through an alias is served from our cache
        for (auto& [original, local] : aliases)
            if (original == msg.getStringAttribute ("path")) f = juce::File (local);
        juce::XmlElement reply ("FILE");
        reply.setAttribute ("path", msg.getStringAttribute ("path"));
        juce::MemoryBlock data;
        if (f.existsAsFile() && f.getSize() <= maxFileBytes && f.loadFileAsData (data))
            reply.setAttribute ("data", data.toBase64Encoding());
        send (c, reply);
    }
    else if (msg.hasTagName ("FILE"))
    {
        const auto original = msg.getStringAttribute ("path");
        juce::MemoryBlock data;
        if (! data.fromBase64Encoding (msg.getStringAttribute ("data")) || data.isEmpty())
        {
            // the sender doesn't have it either: ask the host (it may know someone who does)
            if (server == nullptr) setStatus ("Missing file: " + juce::File (original).getFileName());
            return;
        }
        auto folder = cacheFolder.getChildFile (juce::String::toHexString (original.hashCode64()));
        folder.createDirectory();
        auto local = folder.getChildFile (juce::File (original).getFileName());
        if (local.replaceWithData (data.getData(), data.getSize()))
        {
            aliases[original] = local.getFullPathName();
            daw.project->relinkMissingFiles (folder);
            daw.project->changed();
            setStatus ("Received " + local.getFileName());
        }
    }
}
