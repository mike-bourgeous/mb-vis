# frozen_string_literal: true

require 'stringio'
require 'tempfile'
require 'timeout'

RSpec.describe(MB::Vis::GL) do
  # Use xvfb-run to run this without a display
  context 'with a display', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    after { described_class.close }

    it 'can swap buffers after opening a window' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      expect(described_class.swap).to be_an(Integer)
    end

    it 'keeps the window open if there is no request to close it' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      expect(described_class.poll).to be(true)
    end

    it 'can draw visualizations from a file' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      MB::Vis::FastGL.vis_init
      described_class.replay('spec/vis_testcases/polar_grid.txt')
      expect { MB::Vis::FastGL.vis_draw }.to change(MB::Vis::FastGL, :pending).to(0)
      MB::Vis::FastGL.vis_cleanup
    end

    it 'can reopen a window after closing it' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      described_class.close
      expect { described_class.open('mb-vis spec', width: 320, height: 240) }.not_to raise_error
    end

    it 'raises an error if another thread uses the window' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      thread = Thread.new { described_class.swap }
      thread.report_on_exception = false
      expect { thread.join }.to raise_error(ThreadError, /thread that opened it/)
    end
  end

  describe '.open', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    def open_window(title = 'mb-vis spec', **)
      described_class.open(title, width: 320, height: 240, **)
    end

    after { described_class.close if MB::Vis::FastGL.open? }

    it 'raises an error for sizes that X does not allow' do
      [{ width: 0 }, { height: -1 }, { width: 32_768 }].each do |size|
        expect { open_window(**size) }.to raise_error(ArgumentError, /size/)
      end
    end

    it 'raises an error for null bytes in the title' do
      expect { open_window("mb-vis\0spec") }.to raise_error(ArgumentError, /null/)
    end

    it 'raises an error if there is already a window' do
      open_window
      expect { open_window }.to raise_error(/already exists/)
    end

    context 'when OpenGL cannot be initialized' do
      before { allow(MB::Vis::FastGL).to receive(:init_gl).and_raise('failed') }

      it 'raises the error' do
        expect { open_window }.to raise_error('failed')
      end

      it 'closes the window' do
        begin
          open_window
        rescue RuntimeError
          # Covered above
        end
        expect(MB::Vis::FastGL.open?).to be(false)
      end
    end
  end

  describe '.start', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    def start
      described_class.start('mb-vis spec', width: 320, height: 240)
    end

    after { described_class.stop }

    it 'closes the window when stopped' do
      start
      expect { described_class.stop }.to change(MB::Vis::FastGL, :open?).from(true).to(false)
    end

    it 'can wait until the window closes' do
      start
      Thread.new { sleep 0.3 and described_class.stop }
      expect { Timeout.timeout(5) { described_class.wait } }.to change(MB::Vis::FastGL, :open?).from(true).to(false)
    end

    # Calls stop in another thread, which finishes some time after the window closes
    def stop_slowly
      allow(described_class.instance_variable_get(:@thread)).to receive(:join).and_wrap_original do |join|
        join.call
        sleep 0.3 unless Thread.current == Thread.main
      end
      Thread.new { described_class.stop }
    end

    it 'keeps a new window that opens while another thread is still in stop' do
      start
      stopper = stop_slowly
      described_class.wait
      start
      expect { stopper.join }.not_to change(described_class, :running?).from(true)
    end

    it 'can stop while waiting for a locked frame' do
      start
      MB::Vis::FastGL.push('LOCK_FRAMES')
      sleep 0.2
      expect { Timeout.timeout(2) { described_class.stop } }.not_to raise_error
    end

    it 'raises an error if the window could not be opened' do
      expect { described_class.start('mb-vis spec', width: nil) }.to raise_error(TypeError)
    end

    it 'raises an error if it was already started' do
      start
      expect { described_class.start }.to raise_error(/already started/)
    end
  end

  describe '.replay' do
    let(:data) { "CLEAR\nBINDATA 1\n#{[1, 2, 3, 4, 5, 6, 7, 1].pack('e7l')}\nFRAME\n".b }
    let(:expected) { ["CLEAR\n", [[1, 2, 3, 4, 5, 6, 7, 1]], "\n", "FRAME\n"] }
    let(:pushed) { [] }

    before do
      allow(MB::Vis::FastGL).to receive(:push) { |item| pushed << (item.is_a?(String) ? item : item.to_a) }
    end

    it 'sends commands and points' do
      described_class.replay(StringIO.new(data))
      expect(pushed).to eq(expected)
    end

    it 'can read compressed files' do
      Tempfile.create(['mb-vis-spec', '.gz']) do |f|
        File.binwrite(f.path, Zlib.gzip(data))
        described_class.replay(f.path)
      end
      expect(pushed).to eq(expected)
    end
  end

  describe '.close' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.close }.to raise_error(/not yet/)
    end
  end

  describe '.poll' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.poll }.to raise_error(/not initialized/)
    end
  end

  describe '.swap' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.swap }.to raise_error(/not initialized/)
    end
  end
end
