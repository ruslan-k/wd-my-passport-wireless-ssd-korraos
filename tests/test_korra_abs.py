#!/usr/bin/env python3
"""Exercise the Audiobookshelf client contract against a real korra-webd."""
import json
import tempfile
from pathlib import Path

from test_korra_audiobooks import FAKE_JPG, req, start_webd


def main():
    with tempfile.TemporaryDirectory() as tmp:
        data, cfg = Path(tmp, 'data'), Path(tmp, 'cfg')
        book = data / 'Audiobooks' / 'Автор - Книга'
        book.mkdir(parents=True)
        audio = (b'\xff\xfb\x90\x00' + bytes(413)) * 900
        for name in ('2.mp3', '10.mp3'):
            (book / name).write_bytes(audio)
        (book / '3.opus').touch()
        (book.parent / 'empty.mp3').touch()
        # WebM header: Segment > Info > TimestampScale=1 ms, Duration as float32.
        (book / '11.webm').write_bytes(bytes.fromhex(
            '1a45dfa3 80 18538067 ff 1549a966 8e 2ad7b1 830f4240 4489 844a390694'))
        art = book / 'art'
        art.mkdir()
        (art / 'cover.jpg').write_bytes(FAKE_JPG)
        (book / 'hidden.mp3').symlink_to(cfg / 'app_tokens.conf')
        cfg.mkdir()
        proc, port, cookie = start_webd(str(data), str(cfg))
        web = {'Cookie': cookie}
        apps = '/api/system/app-passwords'

        def call(method, path, body=None, headers=None, expect=200):
            status, hdr, raw = req(port, method, path, body, headers)
            assert status == expect, (method, path.split('?')[0], status, expect)
            if 'application/json' in hdr.get('content-type', ''):
                return json.loads(raw)
            return raw

        try:
            assert call('GET', '/status')['authMethods'] == ['local']
            assert call('GET', '/ping')['success']
            call('GET', '/api/libraries', expect=401)
            app = call('POST', apps, {'scope': 'abs', 'label': 'Tome'}, web)
            other = call('POST', apps, {'scope': 'all'}, web)
            call('POST', '/login', other, expect=401)
            call('POST', '/login', {'username': 'admin', 'password': 'korra'}, expect=401)
            call('GET', '/api/libraries', headers=web, expect=401)
            login = call('POST', '/login', app, {'x-return-tokens': 'true'})
            user = login['user']
            assert user['username'] == app['username'] and user['type'] == 'user'
            auth = {'Authorization': 'Bearer ' + user['accessToken']}
            refresh = {'x-refresh-token': user['refreshToken']}
            assert call('POST', '/auth/refresh', {}, refresh)['user']['accessToken']
            assert call('POST', '/api/authorize', {}, auth)['user']['id'] == user['id']
            call('GET', apps, headers=auth, expect=401)
            call('GET', '/api/me', headers={'Authorization': 'Bearer ' + user['refreshToken']}, expect=401)
            call('GET', '/api/me', headers={'Authorization': auth['Authorization'] + 'x'}, expect=401)
            library = call('GET', '/api/libraries', headers=auth)['libraries'][0]
            assert library['id'] == login['userDefaultLibraryId'] and library['mediaType'] == 'book'
            def get(path):
                return call('GET', path, headers=auth)

            listing = '/api/libraries/' + library['id'] + '/items?minified=1&limit=1'
            assert get(listing + '&page=1')['results'] == []
            item = get(listing)['results'][0]['id']
            url = '/api/items/' + item
            details = get(url + '?expanded=1&include=progress')
            media = details['media']
            assert media['metadata']['title'] == 'Книга' and 3076 < media['duration'] < 3079
            assert len(media['chapters']) == len(media['audioFiles']) == 3
            call('GET', url + '/cover', expect=401)
            assert get(url + '/cover') == FAKE_JPG
            session = call('POST', url + '/play', {'forceDirectPlay': True}, auth)
            tracks = session['audioTracks']
            assert [t['metadata']['filename'] for t in tracks] == ['2.mp3', '10.mp3', '11.webm']
            assert tracks[2]['duration'] == 3031.461 and tracks[2]['mimeType'] == 'audio/webm'
            assert tracks[1]['startOffset'] == tracks[0]['duration']
            stream = tracks[1]['contentUrl']
            call('GET', stream, expect=401)
            assert get(stream + '/download') == audio
            assert call('GET', stream + '?token=' + user['token'], headers={'Range': 'bytes=1-100'}, expect=206) == audio[1:101]
            call('GET', stream, headers={**auth, 'Range': 'bytes=999999-'}, expect=416)
            print('ABS: natural order, tracks, chapters, cover, Range, download PASS')

            sid = '/api/session/' + session['id']
            second = call('POST', apps, {'scope': 'abs'}, web)
            user2 = call('POST', '/login', second)['user']
            auth2 = {'Authorization': 'Bearer ' + user2['token']}
            call('GET', sid, headers=auth2, expect=404)
            call('POST', sid + '/close', {}, auth2, 404)
            progress = '/api/me/progress/' + item
            state = '/api/audiobooks/state'
            pos = tracks[1]['startOffset'] + 2.5
            call('POST', sid + '/sync', {'currentTime': pos, 'timeListened': 2.5}, auth)
            assert abs(get(progress)['currentTime'] - pos) < .01
            assert get(progress)['mediaItemId'] == media['id'] == session['bookId']
            assert get(progress)['libraryItemId'] == item
            saved = call('GET', state, headers=web)['books'][book.name]
            assert saved['idx'] == 1 and saved['pos'] == 2.5
            call('POST', sid + '/close', {}, auth)
            call('GET', sid, headers=auth, expect=404)
            assert abs(call('POST', url + '/play', {}, auth)['currentTime'] - pos) < .01
            call('POST', '/api/session/local', {'libraryItemId': item, 'currentTime': 0, 'updatedAt': 1}, auth)
            assert abs(get(progress)['currentTime'] - pos) < .01
            batch = [{'libraryItemId': item, 'currentTime': 12, 'note': 'x' * 8500}]
            call('PATCH', '/api/me/progress/batch/update', batch, auth)
            assert get(progress)['currentTime'] == 12
            call('PATCH', progress, {'isFinished': True}, auth)
            assert get(progress)['isFinished']
            call('POST', state, {'book': book.name, 'track': '2.mp3', 'idx': 0, 'pos': 6}, web)
            updated = get(progress)
            assert updated['currentTime'] == 6 and not updated['isFinished'], 'Web resume must reset completion immediately'
            call('DELETE', progress, headers=auth)
            call('GET', progress, headers=auth, expect=404)
            print('ABS: live and offline sync, web resume, finish, reset PASS')

            bm = '/api/me/item/' + item + '/bookmark'
            mark = call('POST', bm, {'time': 17, 'title': 'Здесь'}, auth)
            assert get('/api/me/bookmarks')['bookmarks'] == [mark]
            call('PATCH', bm, {'time': 17, 'title': 'Глава'}, auth)
            assert get('/api/me/bookmarks/' + item)['bookmarks'][0]['title'] == 'Глава'
            call('DELETE', bm + '/17', headers=auth)
            assert get('/api/me')['bookmarks'] == []
            print('ABS: bookmarks PASS')
            call('POST', bm, {'time': 1, 'title': ''}, auth, 400)
            call('PATCH', progress, {'currentTime': 'NaN'}, auth, 400)
            # A nested cover folder might be replaced between indexing and streaming.
            art.rename(data / 'outside')
            art.symlink_to(data / 'outside', target_is_directory=True)
            call('GET', url + '/cover', headers=auth, expect=404)
            get('/api/me')
            print('ABS: malformed progress and stale cover guards PASS')
            call('POST', apps + '/revoke', {'id': app['id']}, web)
            for key in ('token', 'accessToken'):
                call('GET', '/api/me', headers={'Authorization': 'Bearer ' + user[key]}, expect=401)
            call('POST', '/auth/refresh', {}, refresh, 401)
            print('ABS: discovery, scoped login, refresh, revocation PASS')
        finally:
            proc.terminate()
            proc.wait(timeout=5)


if __name__ == '__main__':
    main()