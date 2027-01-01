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
        "LOCK_FRAMES\nRESET\nDATASET 0 HIDE\nDATASET 0 JUMP", *(['FRAME'] * 31), # the camera zooms in for 30 frames
        "DATASET 1 GRID off\nDATASET 1 DRAW LINES", *items,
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

  describe 'messages', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    around do |example|
      verbose = described_class.verbose?
      example.run
    ensure
      described_class.verbose = verbose
    end

    # Runs commands in a new window
    def run_commands(*commands)
      MB::Vis::GL.start('messages', width: 100, height: 100)
      described_class.push(*commands)
      described_class.state
    ensure
      MB::Vis::GL.stop
    end

    it 'are not printed when nothing is wrong' do
      described_class.verbose = false
      expect { run_commands('DATASET 1 HIDE', 'DATASET 2 PARENT 1', 'FRAME') }
        .not_to output(/Dataset|NaN|finite|init|cleanup/).to_stderr_from_any_process
    end

    it 'have details when verbose' do
      described_class.verbose = true
      expect { run_commands('DATASET 1 HIDE') }
        .to output(/vis.c:\d+: vis_init.*creating it/m).to_stderr_from_any_process
    end

    it 'are printed for debugging commands even if not verbose' do
      described_class.verbose = false
      expect { run_commands('DATASET 1 DEBUG') }.to output(/Dataset 1:/).to_stderr_from_any_process
    end

    it 'say when datasets are their own parents' do
      expect { run_commands('DATASET 1 PARENT 2', 'DATASET 2 PARENT 1') }
        .to output(/parents of dataset 2 form a loop/).to_stderr_from_any_process
    end
  end

  describe '.state', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    before { MB::Vis::GL.start('mb-vis spec', width: 320, height: 240) }

    after { MB::Vis::GL.stop }

    # Runs commands for dataset 1, and returns its state
    def dataset(*commands)
      described_class.push(*commands.map { |c| "DATASET 1 #{c}" })
      described_class.state[:datasets][1]
    end

    it 'returns the same points that were pushed' do
      described_class.push('CLEAR', points, 'DATASET 1 PUSH')
      expect(described_class.state[:datasets][1][:points]).to eq(points)
    end

    it 'includes points that have not been moved to a dataset' do
      described_class.push('CLEAR', points)
      expect(described_class.state[:scratch][:points]).to eq(points)
    end

    it 'keeps the indices of points that follow a change' do
      described_class.push('CLEAR', 'LINES 2', points)
      expect(described_class.state[:scratch][:points][1.., true]).to eq(points)
    end

    it 'returns changes between points' do
      described_class.push('CLEAR', 'LINES 2', points, 'GRID CUBE')
      expect(described_class.state[:scratch][:changes]).to match(
        { 0 => { draw: :lines, thickness: 2.0 }, 101 => { grid: hash_including(mode: :cube) } }
      )
    end

    it 'returns labels' do
      described_class.push('CLEAR', "LABEL 1 2 3 1 0 0 1 4 !CENTER caf\xe9".b)
      expect(described_class.state[:scratch][:labels]).to eq(
        [{ text: 'café', position: [1, 2, 3], color: [1, 0, 0, 1], marker: 4, style: [:center] }]
      )
    end

    it 'returns labels for points' do
      described_class.push('CLEAR', 'LABEL_INDEX -2 1 1 1 1 0 b')
      expect(described_class.state[:scratch][:labels]).to match([hash_including(text: 'b', index: -2)])
    end

    it 'returns transforms as they were sent' do
      expect(dataset('POS 1 2 3', 'ROT 10 20 30', 'SIZE 4 5 6', 'PARENT 2')).to match(
        hash_including(position: [1, 2, 3], rotation: [10, 20, 30], scale: [4, 5, 6], parent: 2)
      )
    end

    %w[CUBE PLANE WALL POLAR].product([0, -0.5, 1e-9]).each do |mode, step|
      it "can draw a #{mode} grid with a step of #{step}" do
        range = "-1 0 1 #{step}"
        described_class.push("DATASET 1 GRID #{mode} #{range} #{range} #{range} 1 1 1 1 1 1")
        expect { 3.times { described_class.state(timeout: 3) } }.not_to raise_error
      end
    end

    %w[NORMAL WALL].product([0, -0.5, 1e-9]).each do |mode, step|
      it "can draw #{mode} axes with a step of #{step}" do
        range = "-1 0 1 #{step}"
        described_class.push("DATASET 1 AXES #{mode} #{range} #{range} #{range} 1 1 1 1")
        expect { 3.times { described_class.state(timeout: 3) } }.not_to raise_error
      end
    end

    it 'returns grids as they were sent' do
      expect(dataset('GRID CUBE 0 1 2 3 4 5 6 7 8 9 10 11 1 0 0 0 0 1')[:grid]).to match(
        hash_including(x: [0, 1, 2, 3], y: [4, 5, 6, 7], z: [8, 9, 10, 11], walls: %i[left top])
      )
    end

    it 'returns clipping in the same direction as points, unlike the CLIP command' do
      expect(dataset('CLIP -1 1 - - 0.5 -')[:clip]).to eq({ x: [-1, 1], y: [nil, nil], z: [nil, -0.5], labels: false })
    end

    it 'returns the camera' do
      described_class.push("CAMERA 1 2 5 10 20 30\nZOOM 2")
      expect(described_class.state[:camera]).to match(
        hash_including(position: [1, 2], height: 5, rotation: [10, 20, 30], zoom: 2)
      )
    end

    it 'keeps the Z position when moving a dataset on other axes' do
      expect(dataset('POS 0 0 1', 'MOVE 1 0 0', 'MOVE 0 0 0.5')[:position]).to eq([1, 0, 1.5])
    end

    it 'does not divide by an offset interval of zero' do
      described_class.push('CLEAR', points, 'DATASET 1 PUSH', 'DATASET 1 OFFSET 0 1 2 3', 'DATASET 1 SUBSET -5 20')
      sleep 0.1
      expect(described_class.state[:datasets][1][:offset]).to eq({ interval: 1, distance: [1, 2, 3] })
    end

    it 'works while waiting for a locked frame' do
      described_class.push('LOCK_FRAMES')
      sleep 0.1
      expect(described_class.state[:lock_frames]).to be(true)
    end

    it 'raises an error after the timeout' do
      described_class.push("LOCK_FRAMES\nDELAY 2400")
      expect { described_class.state(timeout: 0.1) }.to raise_error(/Timed out/)
    end

    it 'can be interrupted' do
      described_class.push("LOCK_FRAMES\nDELAY 2400")
      expect { Timeout.timeout(0.2) { described_class.state } }.to raise_error(Timeout::Error)
    end

    it 'raises an error if the window closes first' do
      described_class.push("LOCK_FRAMES\nDELAY 2400")
      Thread.new { sleep 0.2 and MB::Vis::GL.stop }
      expect { described_class.state }.to raise_error(/closed/)
    end

    it "returns the current state in the window's thread" do
      MB::Vis::GL.stop
      state = nil
      MB::Vis::GL.start('mb-vis spec', width: 320, height: 240) { state = described_class.state }
      expect(state[:datasets].keys).to eq([-100, 0])
    end

    it 'raises an error if the visualization was not started' do
      MB::Vis::GL.stop
      expect { described_class.state }.to raise_error(/not started/)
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
