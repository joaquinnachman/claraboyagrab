#include "Collection.h"
#include "GrabEngine.h"
#include "Tools.h"

#include <algorithm>

namespace grab
{
namespace
{
    bool isIdChars (const juce::String& s, const char* extra = "")
    {
        return s.isNotEmpty() && s.length() <= 64
            && s.containsOnly (juce::String ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") + extra);
    }

    juce::String segmentAfter (const juce::String& path, const juce::String& marker)
    {
        return path.fromFirstOccurrenceOf (marker, false, true).upToFirstOccurrenceOf ("/", false, false);
    }

    juce::String stripTopic (juce::String s)
    {
        s = s.trim();
        if (s.endsWithIgnoreCase (" - Topic"))
            s = s.dropLastCharacters (8).trim();
        return s == "NA" ? juce::String() : s;
    }

    juce::String str (const juce::var& v)
    {
        return v.isVoid() || v.isUndefined() ? juce::String() : v.toString().trim();
    }

    juce::String spotifyUriToUrl (const juce::String& input)
    {
        // spotify:album:ID  ->  https://open.spotify.com/album/ID
        auto t = input.trim();
        if (t.startsWithIgnoreCase ("spotify:album:") || t.startsWithIgnoreCase ("spotify:playlist:"))
            return "https://open.spotify.com/" + t.substring (8).replaceCharacter (':', '/');
        return {};
    }

    /** yt-dlp -J --flat-playlist: el JSON de la lista, sin bajar nada. */
    juce::var runYtdlpListing (const juce::String& url, Engine& engine, bool withCookies,
                               const std::function<bool()>& shouldStop, juce::String& error)
    {
        juce::StringArray a { Tools::ytdlp().getFullPathName(), "--ignore-config", "--no-warnings", "--encoding", "utf-8",
                              "--flat-playlist", "-J", "--playlist-end", juce::String (maxCollectionTracks) };

        if (auto deno = Tools::deno(); deno.existsAsFile())
            a.addArray (juce::StringArray { "--js-runtimes", "deno:" + deno.getFullPathName() });

        if (withCookies)
            a.addArray (juce::StringArray { "--cookies-from-browser", "firefox" });

        a.addArray (engine.getExtraYtdlpArgs());
        a.addArray (juce::StringArray { "--", url });

        juce::ChildProcess proc;
        if (! proc.start (a, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
        {
            error = TR ("No pude ejecutar yt-dlp. Probá «Reinstalar herramientas» en AJUSTES.");
            return {};
        }

        juce::MemoryOutputStream out;
        char buf[16384];
        const auto deadline = juce::Time::getMillisecondCounter() + 120000;

        for (;;)
        {
            if (shouldStop() || juce::Time::getMillisecondCounter() > deadline)
            {
                proc.kill();
                error = shouldStop() ? juce::String() : TR ("Tardó demasiado en leer la lista.");
                return {};
            }

            const int n = proc.readProcessOutput (buf, (int) sizeof (buf));

            if (n > 0)
            {
                out.write (buf, (size_t) n);
                if (out.getDataSize() > 64 * 1024 * 1024)   // algo raro: no seguir llenando la memoria
                {
                    proc.kill();
                    error = TR ("La lista es demasiado grande.");
                    return {};
                }
                continue;
            }

            if (! proc.isRunning())
                break;

            juce::Thread::sleep (10);
        }

        // La lista viene en una sola línea JSON; los errores de yt-dlp, en líneas "ERROR:".
        juce::String json, lastError;

        for (auto& line : juce::StringArray::fromLines (out.toUTF8()))
        {
            if (line.startsWith ("{") && line.length() > json.length())
                json = line;
            else if (line.startsWith ("ERROR:"))
                lastError = line.substring (6).trim();
        }

        auto parsed = json.isNotEmpty() ? juce::JSON::parse (json) : juce::var();

        if (! parsed.isObject())
            error = Engine::friendlyError (lastError);

        return parsed;
    }
}

//==============================================================================
double Collection::totalDuration() const
{
    double d = 0.0;
    for (auto& t : tracks)
        d += t.durationSec;
    return d;
}

juce::String Collection::folderName() const
{
    auto base = (isAlbum && owner.isNotEmpty() && ! title.containsIgnoreCase (owner)) ? owner + " - " + title : title;
    auto name = juce::File::createLegalFileName (base).trim();

    // Nunca "." ni "..": la carpeta tiene que quedar adentro de la de descargas.
    name = name.trimCharactersAtStart (". ").trimCharactersAtEnd (". ");
    if (name.length() > 100)
        name = name.substring (0, 100).trimCharactersAtEnd (". ");

    return name.isNotEmpty() ? name : juce::String (isAlbum ? "Disco" : "Playlist");
}

//==============================================================================
juce::String spotifyCollectionId (const juce::String& url, bool& isAlbum)
{
    if (auto u = spotifyUriToUrl (url); u.isNotEmpty())
        return spotifyCollectionId (u, isAlbum);

    const auto path = urlPath (url);

    for (auto kind : { "album", "playlist" })
    {
        auto id = segmentAfter (path, "/" + juce::String (kind) + "/");
        if (isIdChars (id))
        {
            isAlbum = juce::String (kind) == "album";
            return id;
        }
    }
    return {};
}

juce::String deezerCollectionId (const juce::String& url, bool& isAlbum)
{
    const auto path = urlPath (url);

    for (auto kind : { "album", "playlist" })
    {
        auto id = segmentAfter (path, "/" + juce::String (kind) + "/");
        if (id.isNotEmpty() && id.containsOnly ("0123456789") && id.length() <= 20)
        {
            isAlbum = juce::String (kind) == "album";
            return id;
        }
    }
    return {};
}

juce::String appleAlbumId (const juce::String& url)
{
    // music.apple.com/ar/album/nombre-del-disco/1440857781   (sin ?i=: con ?i= es un tema)
    const auto path = urlPath (url);
    if (! path.containsIgnoreCase ("/album/") || urlQueryParam (url, "i").isNotEmpty())
        return {};

    auto last = path.trimCharactersAtEnd ("/").fromLastOccurrenceOf ("/", false, false);
    if (last.startsWithIgnoreCase ("id"))
        last = last.substring (2);

    return last.containsOnly ("0123456789") && last.length() <= 20 ? last : juce::String();
}

bool isYouTubeMix (const juce::String& list)
{
    // Mixes automáticos (infinitos) y listas privadas de la cuenta: no son un disco ni una playlist.
    return list.startsWith ("RD") || list.startsWith ("UL") || list == "LL" || list == "WL" || list == "LM";
}

juce::String titleFromSlug (const juce::String& url)
{
    auto slug = urlPath (url).trimCharactersAtEnd ("/").fromLastOccurrenceOf ("/", false, false);
    slug = juce::URL::removeEscapeChars (slug).replaceCharacters ("-_", "  ").trim();

    juce::String out;
    for (auto& w : juce::StringArray::fromTokens (slug, " ", ""))
        if (w.isNotEmpty())
            out << (out.isEmpty() ? "" : " ") << w.substring (0, 1).toUpperCase() << w.substring (1);
    return out;
}

bool isCollectionLink (const juce::String& raw, juce::String& platform)
{
    if (spotifyUriToUrl (raw).isNotEmpty())
    {
        platform = "Spotify";
        return true;
    }

    if (classify (raw, platform) == LinkKind::textSearch)
        return false;

    const auto url = normaliseUrl (raw);
    const auto host = urlHost (url);
    const auto path = urlPath (url).toLowerCase();
    bool album = false;

    if (platform == "Spotify")        return spotifyCollectionId (url, album).isNotEmpty();
    if (platform == "Deezer")         return deezerCollectionId (url, album).isNotEmpty();
    if (platform == "Apple Music")    return appleAlbumId (url).isNotEmpty() || path.contains ("/playlist/");
    if (platform == "TIDAL" || platform == "Amazon Music")
        return path.contains ("/album/") || path.contains ("/playlist/") || path.contains ("/albums/") || path.contains ("/playlists/");

    if (platform == "YouTube" || platform == "YouTube Music")
    {
        const auto list = urlQueryParam (url, "list");

        if (path.startsWith ("/browse/mpre"))
            return true;   // disco de YouTube Music

        if (list.isEmpty() || isYouTubeMix (list))
            return false;

        return path == "/playlist" || path.startsWith ("/watch") || host == "youtu.be";
    }

    if (platform == "SoundCloud")     return path.contains ("/sets/");
    if (platform == "Bandcamp")       return path.contains ("/album/");

    return false;
}

//==============================================================================
Collection parseSpotifyCollectionEmbed (const std::string& html)
{
    Collection c;
    c.platform = "Spotify";
    c.needsMatching = true;

    const std::string open = "<script id=\"__NEXT_DATA__\" type=\"application/json\">";
    const auto a = html.find (open);
    const auto b = a == std::string::npos ? a : html.find ("</script>", a);

    if (a == std::string::npos || b == std::string::npos)
        return c;

    const auto json = juce::JSON::parse (juce::String::fromUTF8 (html.data() + a + open.size(), (int) (b - a - open.size())));
    const auto ent = json.getProperty ("props", {}).getProperty ("pageProps", {}).getProperty ("state", {})
                         .getProperty ("data", {}).getProperty ("entity", {});

    if (! ent.isObject())
        return c;

    c.isAlbum = str (ent.getProperty ("type", {})) == "album";
    c.title = str (ent.getProperty ("name", {}));
    if (c.title.isEmpty())
        c.title = str (ent.getProperty ("title", {}));
    c.owner = str (ent.getProperty ("subtitle", {}));

    if (auto* imgs = ent.getProperty ("visualIdentity", {}).getProperty ("image", {}).getArray(); imgs != nullptr && ! imgs->isEmpty())
        c.coverUrl = str (imgs->getReference (0).getProperty ("url", {}));
    if (c.coverUrl.isEmpty())
        if (auto* srcs = ent.getProperty ("coverArt", {}).getProperty ("sources", {}).getArray(); srcs != nullptr && ! srcs->isEmpty())
            c.coverUrl = str (srcs->getReference (0).getProperty ("url", {}));

    if (auto* list = ent.getProperty ("trackList", {}).getArray())
    {
        for (auto& tr : *list)
        {
            CollectionTrack t;
            t.title = str (tr.getProperty ("title", {}));
            t.artist = str (tr.getProperty ("subtitle", {})).replace (juce::String::fromUTF8 ("\xc2\xa0"), " ");
            t.durationSec = (double) tr.getProperty ("duration", 0) / 1000.0;

            const auto uri = str (tr.getProperty ("uri", {}));
            if (uri.startsWith ("spotify:track:") && isIdChars (uri.substring (14)))
                t.sourceUrl = "https://open.spotify.com/track/" + uri.substring (14);

            if (t.title.isEmpty())
                continue;

            t.match = CollectionTrack::Match::waiting;
            t.number = (int) c.tracks.size() + 1;
            c.tracks.push_back (t);
        }
    }

    c.totalCount = (int) c.tracks.size();
    return c;
}

Collection parseDeezerCollection (const juce::var& coll, const juce::var& tracksJson, bool isAlbum)
{
    Collection c;
    c.platform = "Deezer";
    c.isAlbum = isAlbum;
    c.needsMatching = true;
    c.title = str (coll.getProperty ("title", {}));
    c.owner = isAlbum ? str (coll.getProperty ("artist", {}).getProperty ("name", {}))
                      : str (coll.getProperty ("creator", {}).getProperty ("name", {}));
    c.coverUrl = str (coll.getProperty (isAlbum ? "cover_medium" : "picture_medium", {}));
    c.totalCount = (int) coll.getProperty ("nb_tracks", 0);

    auto data = tracksJson.getProperty ("data", {});
    if (! data.isArray())
        data = coll.getProperty ("tracks", {}).getProperty ("data", {});

    if (auto* list = data.getArray())
    {
        for (auto& d : *list)
        {
            CollectionTrack t;
            t.title = str (d.getProperty ("title", {}));
            t.artist = str (d.getProperty ("artist", {}).getProperty ("name", {}));
            t.durationSec = (double) d.getProperty ("duration", 0);
            t.sourceUrl = str (d.getProperty ("link", {}));

            if (t.sourceUrl.isEmpty())
                if (auto id = str (d.getProperty ("id", {})); id.containsOnly ("0123456789") && id.isNotEmpty())
                    t.sourceUrl = "https://www.deezer.com/track/" + id;

            if (t.title.isEmpty())
                continue;

            t.match = CollectionTrack::Match::waiting;
            t.number = (int) c.tracks.size() + 1;
            c.tracks.push_back (t);
        }
    }

    c.totalCount = juce::jmax (c.totalCount, (int) c.tracks.size());
    return c;
}

Collection parseItunesAlbum (const juce::var& lookup)
{
    Collection c;
    c.platform = "Apple Music";
    c.isAlbum = true;
    c.needsMatching = true;

    struct Row { int disc, number; CollectionTrack t; };
    std::vector<Row> rows;

    if (auto* results = lookup.getProperty ("results", {}).getArray())
    {
        for (auto& r : *results)
        {
            const auto wrapper = str (r.getProperty ("wrapperType", {}));

            if (wrapper == "collection")
            {
                c.title = str (r.getProperty ("collectionName", {}));
                c.owner = str (r.getProperty ("artistName", {}));
                c.coverUrl = str (r.getProperty ("artworkUrl100", {})).replace ("100x100", "300x300");
                c.totalCount = (int) r.getProperty ("trackCount", 0);
            }
            else if (wrapper == "track" && str (r.getProperty ("kind", {})) == "song")
            {
                Row row;
                row.disc = (int) r.getProperty ("discNumber", 1);
                row.number = (int) r.getProperty ("trackNumber", 0);
                row.t.title = str (r.getProperty ("trackName", {}));
                row.t.artist = str (r.getProperty ("artistName", {}));
                row.t.durationSec = (double) r.getProperty ("trackTimeMillis", 0) / 1000.0;
                row.t.sourceUrl = str (r.getProperty ("trackViewUrl", {})).upToFirstOccurrenceOf ("&uo=", false, false);
                row.t.match = CollectionTrack::Match::waiting;

                if (row.t.title.isNotEmpty())
                    rows.push_back (row);
            }
        }
    }

    std::stable_sort (rows.begin(), rows.end(), [] (const Row& a, const Row& b)
    {
        return a.disc != b.disc ? a.disc < b.disc : a.number < b.number;
    });

    for (auto& r : rows)
    {
        r.t.number = (int) c.tracks.size() + 1;
        c.tracks.push_back (r.t);
    }

    c.totalCount = juce::jmax (c.totalCount, (int) c.tracks.size());
    return c;
}

Collection parseYtdlpPlaylist (const juce::var& json, const juce::String& platform)
{
    Collection c;
    c.platform = platform;
    c.title = str (json.getProperty ("title", {}));
    c.owner = stripTopic (str (json.getProperty ("artist", {})));
    if (c.owner.isEmpty()) c.owner = stripTopic (str (json.getProperty ("uploader", {})));
    if (c.owner.isEmpty()) c.owner = stripTopic (str (json.getProperty ("channel", {})));

    const auto extractor = str (json.getProperty ("extractor_key", {}));
    c.isAlbum = extractor.containsIgnoreCase ("Album");

    // Los discos de YouTube Music vienen como "Album - Nombre"
    if (c.title.startsWith ("Album - "))
    {
        c.title = c.title.substring (8).trim();
        c.isAlbum = true;
    }

    c.totalCount = (int) json.getProperty ("playlist_count", 0);

    if (auto* thumbs = json.getProperty ("thumbnails", {}).getArray(); thumbs != nullptr && ! thumbs->isEmpty())
        c.coverUrl = str (thumbs->getReference (thumbs->size() - 1).getProperty ("url", {}));

    if (auto* entries = json.getProperty ("entries", {}).getArray())
    {
        for (auto& e : *entries)
        {
            if (! e.isObject())
                continue;

            CollectionTrack t;
            const auto id = str (e.getProperty ("id", {}));
            const auto ie = str (e.getProperty ("ie_key", {}));
            t.url = str (e.getProperty ("url", {}));
            if (t.url.isEmpty())
                t.url = str (e.getProperty ("webpage_url", {}));

            const bool youtube = ie == "Youtube" || t.url.contains ("youtube.com/") || t.url.contains ("youtu.be/");

            if (youtube && isIdChars (id, "-_"))
            {
                t.videoId = id;
                if (! t.url.startsWithIgnoreCase ("http"))
                    t.url = "https://www.youtube.com/watch?v=" + id;
            }

            if (! t.url.startsWithIgnoreCase ("https://") && ! t.url.startsWithIgnoreCase ("http://"))
                continue;

            t.title = str (e.getProperty ("title", {}));
            if (t.title.isEmpty() || t.title == "NA")
            {
                t.title = titleFromSlug (t.url);
                t.titleIsGuess = true;
            }

            // Videos borrados o privados de una playlist de YouTube
            if (t.title == "[Private video]" || t.title == "[Deleted video]")
                continue;

            // Artista: el de verdad (YouTube Music lo da como canal "Artista - Topic"); el canal común
            // de un video no es el artista, así que ese no.
            const auto channel = str (e.getProperty ("channel", {})).isNotEmpty() ? str (e.getProperty ("channel", {}))
                                                                                 : str (e.getProperty ("uploader", {}));
            t.artist = stripTopic (str (e.getProperty ("artist", {})));
            if (t.artist.isEmpty() && channel.endsWithIgnoreCase (" - Topic"))
                t.artist = stripTopic (channel);
            if (t.artist.isEmpty() && c.isAlbum)
                t.artist = c.owner;

            t.durationSec = (double) e.getProperty ("duration", 0.0);
            t.match = CollectionTrack::Match::direct;
            t.number = (int) c.tracks.size() + 1;
            c.tracks.push_back (t);
        }
    }

    if (c.owner.isEmpty() && c.isAlbum && ! c.tracks.empty())
        c.owner = c.tracks.front().artist;

    c.totalCount = juce::jmax (c.totalCount, (int) c.tracks.size());
    return c;
}

CollectionTrack::Match judgeMatch (const std::vector<Candidate>& ranked)
{
    if (ranked.empty())
        return CollectionTrack::Match::notFound;
    return ranked.front().durationMatch ? CollectionTrack::Match::found : CollectionTrack::Match::unsure;
}

CollectionPlan planDownload (const Collection& c, const std::vector<bool>& checked)
{
    using Match = CollectionTrack::Match;
    CollectionPlan plan;
    plan.folder = c.folderName();

    for (size_t i = 0; i < c.tracks.size(); ++i)
    {
        if (i >= checked.size() || ! checked[i])
            continue;

        const auto& t = c.tracks[i];

        if (t.match == Match::direct)
        {
            plan.now.push_back ({ t.url, t.titleIsGuess ? juce::String() : t.title, t.artist, t.number });
        }
        else if (t.match == Match::found)
        {
            // Se baja lo de YouTube Music; el nombre del archivo, el del original (Spotify, etc.)
            plan.now.push_back ({ t.best.url(), t.title, t.artist, t.number });
        }
        else
        {
            // Dudoso o no encontrado: lo elegís vos, como un tema suelto (con su duración para comparar).
            const auto query = t.sourceUrl.isNotEmpty() ? t.sourceUrl : (t.artist + " " + t.title).trim();
            const bool repeated = std::any_of (plan.toChoose.begin(), plan.toChoose.end(),
                                               [&] (const CollectionPlan::ToChoose& x) { return x.query == query; });
            if (query.isNotEmpty() && ! repeated)
                plan.toChoose.push_back ({ query, t.number });
        }
    }

    return plan;
}

//==============================================================================
Collection fetchCollection (const juce::String& input, Engine& engine, const std::function<bool()>& shouldStop)
{
    Collection c;
    juce::String platform;

    if (! isCollectionLink (input, platform))
    {
        c.error = TR ("Ese link no es de un disco ni de una playlist.");
        return c;
    }

    auto url = spotifyUriToUrl (input);
    if (url.isEmpty())
        url = normaliseUrl (input);

    const auto path = urlPath (url).toLowerCase();
    bool album = false;

    if (platform == "Spotify")
    {
        const auto id = spotifyCollectionId (url, album);
        c = parseSpotifyCollectionEmbed (fetchUrlText ("https://open.spotify.com/embed/" + juce::String (album ? "album/" : "playlist/") + id)
                                             .toStdString());
        if (c.tracks.empty())
            c.error = album ? TR ("No pude leer el disco en Spotify.")
                            : TR ("No pude leer la playlist de Spotify. ¿Es privada? Hacela pública un momento o pasala a YouTube Music.");
    }
    else if (platform == "Deezer")
    {
        const auto id = deezerCollectionId (url, album);
        const auto base = "https://api.deezer.com/" + juce::String (album ? "album/" : "playlist/") + id;
        const auto coll = juce::JSON::parse (fetchUrlText (base));
        const auto tracks = shouldStop() ? juce::var() : juce::JSON::parse (fetchUrlText (base + "/tracks?limit=" + juce::String (maxCollectionTracks)));
        c = parseDeezerCollection (coll, tracks, album);
        if (c.tracks.empty())
            c.error = TR ("No pude leer la lista en Deezer.");
    }
    else if (platform == "Apple Music")
    {
        if (path.contains ("/playlist/"))
        {
            c.error = TR ("Las playlists de Apple Music no se pueden leer desde afuera. Pegá un disco, o la misma playlist de Spotify o YouTube Music.");
        }
        else
        {
            auto country = urlPath (url).trimCharactersAtStart ("/").upToFirstOccurrenceOf ("/", false, false).toLowerCase();
            if (country.length() != 2 || ! country.containsOnly ("abcdefghijklmnopqrstuvwxyz"))
                country = "us";

            c = parseItunesAlbum (juce::JSON::parse (fetchUrlText ("https://itunes.apple.com/lookup?id=" + appleAlbumId (url)
                                                                    + "&entity=song&limit=" + juce::String (maxCollectionTracks)
                                                                    + "&country=" + country)));
            if (c.tracks.empty())
                c.error = TR ("No pude leer el disco en Apple Music.");
        }
    }
    else if (platform == "TIDAL" || platform == "Amazon Music")
    {
        c.error = TR ("Todavía no puedo leer discos ni playlists de ") + platform
                + TR (". Pegá el mismo de Spotify, Apple Music, Deezer o YouTube Music.");
    }
    else
    {
        // YouTube, YouTube Music, SoundCloud, Bandcamp: yt-dlp lee la lista.
        if (! Tools::ytdlp().existsAsFile())
        {
            c.error = TR ("Faltan las herramientas: tocá INSTALAR.");
            return c;
        }

        juce::String error;
        auto json = runYtdlpListing (url, engine, false, shouldStop, error);

        // Si es privada y está activada la sesión de Firefox, otra vez con la sesión.
        if (! json.isObject() && ! shouldStop() && engine.getUseFirefoxCookies())
            json = runYtdlpListing (url, engine, true, shouldStop, error);

        if (shouldStop())
            return {};

        c = parseYtdlpPlaylist (json, platform);

        if (c.tracks.empty())
            c.error = error.isNotEmpty() ? error : TR ("No encontré temas en esa lista.");

        // Un video adentro de una playlist: también se puede bajar ese solo.
        if (const auto v = urlQueryParam (url, "v"); isIdChars (v, "-_") && (path.startsWith ("/watch")))
            c.singleUrl = "https://www.youtube.com/watch?v=" + v;
        else if (urlHost (url) == "youtu.be")
            if (const auto id = path.trimCharactersAtStart ("/"); isIdChars (id, "-_"))
                c.singleUrl = "https://www.youtube.com/watch?v=" + id;
    }

    c.platform = platform;

    if ((int) c.tracks.size() > maxCollectionTracks)
        c.tracks.resize ((size_t) maxCollectionTracks);

    c.totalCount = juce::jmax (c.totalCount, (int) c.tracks.size());
    return c;
}

//==============================================================================
CollectionLoader::CollectionLoader (Engine& e) : juce::Thread ("Claraboya Grab - discos"), engine (e)
{
    startThread();
}

CollectionLoader::~CollectionLoader()
{
    ++latestGen;
    signalThreadShouldExit();
    notify();
    stopThread (10000);
}

int CollectionLoader::request (const juce::String& link)
{
    const int gen = ++latestGen;

    {
        const juce::ScopedLock sl (lock);
        pendingLink = link;
        hasPending = true;
        state = {};
        state.generation = gen;
        state.phase = State::Phase::loading;
        state.link = link;
    }

    ++revision;
    notify();
    return gen;
}

void CollectionLoader::clear()
{
    const int gen = ++latestGen;

    {
        const juce::ScopedLock sl (lock);
        hasPending = false;
        state = {};
        state.generation = gen;
    }

    ++revision;
}

CollectionLoader::State CollectionLoader::getState() const
{
    const juce::ScopedLock sl (lock);
    return state;
}

void CollectionLoader::injectForTesting (const State& s)
{
    const int gen = ++latestGen;

    {
        const juce::ScopedLock sl (lock);
        hasPending = false;
        state = s;
        state.generation = gen;
    }

    ++revision;
}

void CollectionLoader::publish (int gen, const std::function<void (State&)>& fn)
{
    {
        const juce::ScopedLock sl (lock);
        if (gen != state.generation)
            return;
        fn (state);
    }

    ++revision;
}

void CollectionLoader::run()
{
    while (! threadShouldExit())
    {
        juce::String link;
        int gen = 0;

        {
            const juce::ScopedLock sl (lock);
            if (hasPending)
            {
                link = pendingLink;
                hasPending = false;
                gen = latestGen.load();
            }
        }

        if (gen == 0 || link.isEmpty())
        {
            wait (500);
            continue;
        }

        auto c = fetchCollection (link, engine, [this, gen] { return isStale (gen); });

        if (isStale (gen))
            continue;

        if (c.tracks.empty())
        {
            const auto msg = c.error.isNotEmpty() ? c.error : TR ("No encontré temas en ese link.");
            publish (gen, [&] (State& s) { s.phase = State::Phase::failed; s.collection = c; s.collection.error = msg; });
            continue;
        }

        publish (gen, [&] (State& s)
        {
            s.collection = c;
            s.phase = c.needsMatching ? State::Phase::matching : State::Phase::ready;
        });

        if (c.needsMatching)
        {
            matchAll (gen, c);

            if (! isStale (gen))
                publish (gen, [] (State& s) { s.phase = State::Phase::ready; });
        }
    }
}

void CollectionLoader::matchAll (int gen, Collection& c)
{
    // Cada tema se busca en YouTube Music como si lo pegaras suelto (de a 3 a la vez).
    juce::ThreadPool pool (3);
    const auto stale = [this, gen] { return isStale (gen); };

    for (size_t i = 0; i < c.tracks.size(); ++i)
    {
        const auto track = c.tracks[i];

        pool.addJob (std::function<juce::ThreadPoolJob::JobStatus()> ([this, gen, i, track, stale]() -> juce::ThreadPoolJob::JobStatus
        {
            if (stale())
                return juce::ThreadPoolJob::jobHasFinished;

            publish (gen, [i] (State& s)
            {
                if (i < s.collection.tracks.size())
                    s.collection.tracks[i].match = CollectionTrack::Match::searching;
            });

            TrackQuery q;
            q.title = track.title;
            q.artist = track.artist;
            q.durationSec = track.durationSec;

            juce::String error;
            auto items = searchYTMusic (q.searchText(), SearchKind::songs, error);

            if (items.empty() && ! stale())
            {
                juce::String error2;
                items = searchWithYtdlp (q.searchText(), SearchKind::songs, error2, stale);
            }

            if (stale())
                return juce::ThreadPoolJob::jobHasFinished;

            rankCandidates (items, q);
            const auto verdict = judgeMatch (items);

            publish (gen, [&] (State& s)
            {
                if (i >= s.collection.tracks.size())
                    return;

                auto& t = s.collection.tracks[i];
                t.match = verdict;
                if (! items.empty())
                    t.best = items.front();
                ++s.searched;
            });

            return juce::ThreadPoolJob::jobHasFinished;
        }));
    }

    while (pool.getNumJobs() > 0)
    {
        if (stale())
        {
            pool.removeAllJobs (true, 15000);
            return;
        }
        wait (50);
    }
}
}
