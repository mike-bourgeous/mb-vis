# frozen_string_literal: true

require 'timeout'

RSpec.describe(MB::Vis::FastGL) do
  let(:points) do
    Numo::SFloat.new(100, 8).rand.tap { |p| p[true, 7] = Numo::SFloat.cast(p[true, 7] > 0.9) }
  end

  # Too big to have more than one in the queue
  let(:many_points) { Numo::SFloat.zeros(30_000, 8) }

  # Use xvfb-run to run this without a display
  context 'with a window', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    before { MB::Vis::GL.start('mb-vis spec', width: 320, height: 240) }

    after { MB::Vis::GL.stop }

    def restart
      MB::Vis::GL.stop
      MB::Vis::GL.start('mb-vis spec', width: 320, height: 240)
    end

    # Draws the items in a new window without any animation, and returns the pixels
    def draw(*items)
      restart
      described_class.push(
        "LOCK_FRAMES\nRESET\nDATASET 0 HIDE\nDATASET 1 GRID off\nDATASET 1 DRAW LINES", *items,
        "DATASET 1 PUSH\nRECORD #{file}\nFRAME\nEND_RECORDING\nFRAME"
      )
      MB::Vis::GL.stop(drain: 10) # finishes writing the file

      File.binread(file, 320 * 240 * 4)
    ensure
      File.delete(file)
    end

    def file
      "/tmp/mb-vis-spec-#{Process.pid}.bgra.data"
    end

    # Makes the window's thread stop reading, and fills the queue
    def fill_queue
      described_class.push("LOCK_FRAMES\nDELAY 2400")
      sleep 0.1
      described_class.push(many_points)
    end

    it 'draws something' do
      expect(draw(points) == draw).to be(false)
    end

    it 'draws the same thing for points and text' do
      text = points.to_a.map { |p| format("DATA#{' %.9g' * 7} %d", *p) }
      expect(draw(points) == draw(*text)).to be(true)
    end

    it 'accepts views and other types' do
      view = Numo::DFloat.zeros(100, 16)[true, (0..).step(2)]
      view.store(points)
      expect(draw(view) == draw(points)).to be(true)
    end

    it 'can send more points than fit in the queue' do
      expect { Timeout.timeout(5) { 20.times { described_class.push(many_points, many_points) } } }.not_to raise_error
    end

    it 'returns false if the queue is full for too long' do
      fill_queue
      expect(described_class.push('CLEAR', many_points, timeout: 0)).to be(false)
    end

    it 'can finish everything before closing' do
      200.times { described_class.push("LOCK_FRAMES\nFRAME") }
      MB::Vis::GL.stop(drain: 10)
      expect(described_class.pending).to eq(0)
    end

    it 'can finish everything without closing' do
      200.times { described_class.push("LOCK_FRAMES\nFRAME") }
      MB::Vis::GL.drain(10)
      expect([described_class.pending, MB::Vis::GL.running?]).to eq([0, true])
    end

    it 'returns true if there is space' do
      expect(described_class.push('CLEAR', timeout: 0)).to be(true)
    end

    it 'can be interrupted while waiting for space' do
      fill_queue
      expect { Timeout.timeout(0.3) { described_class.push(many_points) } }.to raise_error(Timeout::Error)
    end

    it 'raises an error if the window closes while waiting for space' do
      fill_queue
      Thread.new { sleep 0.3 and MB::Vis::GL.stop }
      expect { Timeout.timeout(5) { described_class.push(many_points) } }.to raise_error(/not started/)
    end
  end

  describe '.push' do
    it 'raises an error for the wrong number of columns' do
      expect { described_class.push(Numo::SFloat.zeros(8, 7)) }.to raise_error(ArgumentError, /8 columns/)
    end

    it 'raises an error for the wrong number of dimensions' do
      expect { described_class.push(Numo::SFloat.zeros(8)) }.to raise_error(ArgumentError, /2 dimensions/)
    end

    it 'raises an error for null bytes' do
      expect { described_class.push("CLEAR\0") }.to raise_error(ArgumentError, /null/)
    end

    it 'raises an error for binary data' do
      expect { described_class.push("CLEAR\nBINDATA 5") }.to raise_error(ArgumentError, /BINDATA/)
    end

    it 'raises an error for a negative timeout' do
      expect { described_class.push('CLEAR', timeout: -1) }.to raise_error(ArgumentError)
    end

    it 'raises an error if the visualization was not started' do
      expect { described_class.push('CLEAR') }.to raise_error(/not started/)
    end
  end
end
