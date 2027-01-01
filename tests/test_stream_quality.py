import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "platform" / "windows"))
from app import StreamProxy, parse_player


class StreamQualityTests(unittest.TestCase):
    def test_low_resolution_precedes_codec_preference(self):
        entries = [
            ("#EXT-X-STREAM-INF:CODECS=avc1,RESOLUTION=1920x1080,BANDWIDTH=5000000", "h264-1080.m3u8"),
            ("#EXT-X-STREAM-INF:CODECS=vp09,RESOLUTION=640x360,BANDWIDTH=900000", "vp9-360.m3u8"),
            ("#EXT-X-STREAM-INF:CODECS=avc1,RESOLUTION=640x360,BANDWIDTH=300000", "h264-360-low.m3u8"),
            ("#EXT-X-STREAM-INF:CODECS=avc1,RESOLUTION=640x360,BANDWIDTH=500000", "h264-360-high.m3u8"),
            ("#EXT-X-STREAM-INF:CODECS=avc1,RESOLUTION=426x240,BANDWIDTH=400000", "h264-240.m3u8"),
        ]
        ordered = [uri for _, uri in StreamProxy.variant_candidates(entries)]
        self.assertEqual(ordered, ["h264-360-low.m3u8", "h264-360-high.m3u8", "vp9-360.m3u8",
                                   "h264-240.m3u8", "h264-1080.m3u8"])

    def test_hls_quality_label_uses_low_rendition(self):
        response = {
            "playabilityStatus": {"status": "OK"},
            "streamingData": {
                "hlsManifestUrl": "https://example.test/master.m3u8",
                "adaptiveFormats": [
                    {"mimeType": "video/mp4; codecs=\"avc1.640028\"", "qualityLabel": "1080p", "height": 1080},
                    {"mimeType": "video/webm; codecs=\"vp09.00.21.08\"", "qualityLabel": "360p", "height": 360},
                ],
            },
        }
        video = {"id": "video1234567", "quality": ""}
        self.assertTrue(parse_player(response, video))
        self.assertEqual(video["quality"], "HLS 360p")

    def test_hls_label_does_not_claim_1080_when_only_high_ladder_is_known(self):
        response = {
            "playabilityStatus": {"status": "OK"},
            "streamingData": {
                "hlsManifestUrl": "https://example.test/master.m3u8",
                "adaptiveFormats": [
                    {"mimeType": "video/mp4; codecs=\"avc1.640028\"", "qualityLabel": "1080p", "height": 1080},
                ],
            },
        }
        video = {"id": "video1234567", "quality": ""}
        self.assertTrue(parse_player(response, video))
        self.assertEqual(video["quality"], "HLS (360p target)")


if __name__ == "__main__":
    unittest.main()